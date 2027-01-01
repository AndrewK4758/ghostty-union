#include "AppConfig.h"
#include "AppConfigMobileParser.h"
#include "HandoffBannerWidget.h"
#include "LeasedCloseModal.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "MobilePairDialog.h"
#include "QrCodeEncoder.h"
#include "SessionState.h"
#include "TerminalBackend.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QSignalSpy>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#ifndef Q_OS_WIN
#include <QSocketNotifier>
#include <sys/stat.h>
#endif

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionHandoff;

namespace {

class FakeDaemonBackend final : public TerminalBackend {
    Q_OBJECT
public:
    explicit FakeDaemonBackend(QObject *parent = nullptr) : TerminalBackend(parent) {}

    Kind kind() const noexcept override { return Kind::DaemonBacked; }
    bool start(const ShellLaunchPlan &, const QString &pid, const QString &, uint16_t, uint16_t) override {
        m_paneId = pid;
        m_active = true;
        return true;
    }
    void stop(bool detachOnly) override {
        m_lastStopDetachOnly = detachOnly;
        m_stopCalled = true;
        if (m_stopCalledOut) *m_stopCalledOut = true;
        if (m_detachOnlyOut) *m_detachOnlyOut = detachOnly;
        m_active = false;
    }
    bool isActive() const noexcept override { return m_active; }
    void writeBytes(const uint8_t *data, size_t len) override {
        written.append(QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(len)));
    }
    void resize(uint16_t cols, uint16_t rows, uint32_t, uint32_t) override {
        ++resizeCalls;
        lastResize = QSize(cols, rows);
    }
    QString foregroundCwd() const override { return m_cwd; }
    bool isEchoOffCanonical() const override { return m_echoOff; }
    bool isMobileLeased() const noexcept override { return m_leased; }
    uint64_t leaseEpoch() const noexcept override { return m_epoch; }
    QSize leasedDimensions() const noexcept override { return m_leasedDims; }
    QString leaseHolderDeviceId() const override { return m_holderDev; }
    void requestAcquireLease(uint16_t cols, uint16_t rows, bool force) override {
        lastAcquireForce = force;
        lastAcquireDims = QSize(cols, rows);
        ++acquireCalls;
    }
    void retryAttachWithFormatter() override { ++formatterRetryCalls; }

    void setLeased(bool leased, uint16_t cols, uint16_t rows, const QString &dev = {}) {
        m_leased = leased;
        m_leasedDims = QSize(cols, rows);
        m_holderDev = dev;
        ++m_epoch;
        Q_EMIT leaseStateChanged(leased, m_epoch, cols, rows, dev);
    }
    void setDisconnected() {
        m_active = false;
        m_echoOff = true;
        Q_EMIT daemonDisconnected();
    }

    QString m_paneId;
    QString m_cwd = QStringLiteral("/tmp");
    bool m_active = true;
    bool m_echoOff = true;
    bool m_leased = false;
    uint64_t m_epoch = 1;
    QSize m_leasedDims;
    QString m_holderDev;
    QByteArray written;
    int resizeCalls = 0;
    QSize lastResize;
    bool lastAcquireForce = false;
    QSize lastAcquireDims;
    int acquireCalls = 0;
    int formatterRetryCalls = 0;
    bool m_stopCalled = false;
    bool m_lastStopDetachOnly = false;
    bool *m_stopCalledOut = nullptr;
    bool *m_detachOnlyOut = nullptr;
};

bool writeText(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size() && f.flush();
}

bool hasDiagCode(const QList<ConfigDiagnostic> &diags, const QString &code) {
    for (const auto &d : diags) {
        if (d.code == code) return true;
    }
    return false;
}

bool checkFinderAt(const QrMatrix &m, int ox, int oy) {
    for (int dy = 0; dy < 7; ++dy) {
        for (int dx = 0; dx < 7; ++dx) {
            const bool expected = (dx == 0 || dx == 6 || dy == 0 || dy == 6) ||
                                  (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4);
            if (m.at(ox + dx, oy + dy) != expected) return false;
        }
    }
    return true;
}

} // namespace

class DesktopHandoffUiTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_iso.activate());
    }

    void testAppConfigDefaultsValidAndFailClosed() {
        const auto defaults = AppConfig::defaults();
        QCOMPARE(defaults->session.daemonEnabled, false);
        QVERIFY(defaults->mobile.relayUrl.isEmpty());
        QCOMPARE(defaults->mobile.idleTimeoutMinutes, 30);
        QCOMPARE(defaults->mobile.allowRemotePaneManage, true);
        QVERIFY(defaults->mobile.directListen.isEmpty());
        QVERIFY(defaults->mobile.directAdvertise.isEmpty());

        const QByteArray tpl = generateStarterConfigTemplate();
        QVERIFY(tpl.contains("daemon_enabled = false"));
        QVERIFY(tpl.contains("[mobile]"));
        QVERIFY(tpl.contains("relay_url"));
        QVERIFY(tpl.contains("idle_timeout_minutes = 30"));
        QVERIFY(tpl.contains("allow_remote_pane_manage = true"));
        QVERIFY(tpl.contains("direct_listen"));
        QVERIFY(tpl.contains("direct_advertise"));

        const QString validPath = QDir(m_iso.rootPath()).filePath(QStringLiteral("valid-mobile.toml"));
        QVERIFY(writeText(validPath,
                          "[session]\n"
                          "daemon_enabled = true\n"
                          "[mobile]\n"
                          "relay_url = \"wss://relay.example.com\"\n"
                          "idle_timeout_minutes = 45\n"
                          "allow_remote_pane_manage = false\n"
                          "direct_listen = \"192.168.50.10:39471\"\n"
                          "direct_advertise = \"[fd00::1]:39471\"\n"));
        CliConfigOverrides validOv;
        validOv.configPath = validPath;
        const ConfigLoadResult validRes = loadAppConfig(validOv);
        QVERIFY(!validRes.fatalError);
        QCOMPARE(validRes.config->session.daemonEnabled, true);
        QCOMPARE(validRes.config->mobile.relayUrl, QStringLiteral("wss://relay.example.com"));
        QCOMPARE(validRes.config->mobile.idleTimeoutMinutes, 45);
        QCOMPARE(validRes.config->mobile.allowRemotePaneManage, false);
        QCOMPARE(validRes.config->mobile.directListen, QStringLiteral("192.168.50.10:39471"));
        QCOMPARE(validRes.config->mobile.directAdvertise, QStringLiteral("[fd00::1]:39471"));
        QVERIFY(!hasDiagCode(validRes.diagnostics, QStringLiteral("config.key.unknown")));
        QVERIFY(!hasDiagCode(validRes.diagnostics, QStringLiteral("config.field.invalid")));

        const QString badPath = QDir(m_iso.rootPath()).filePath(QStringLiteral("bad-mobile.toml"));
        QVERIFY(writeText(badPath,
                          "[mobile]\n"
                          "relay_url = \"ws://relay.example.com\"\n"
                          "idle_timeout_minutes = 0\n"
                          "allow_remote_pane_manage = \"nope\"\n"
                          "direct_listen = \"http://192.168.1.1:80\"\n"
                          "direct_advertise = \"192.168.1.1:99999\"\n"
                          "unknown_opt = 1\n"));
        CliConfigOverrides badOv;
        badOv.configPath = badPath;
        const ConfigLoadResult badRes = loadAppConfig(badOv);
        QVERIFY(badRes.config->mobile.relayUrl.isEmpty());
        QCOMPARE(badRes.config->mobile.idleTimeoutMinutes, 30);
        QCOMPARE(badRes.config->mobile.allowRemotePaneManage, true);
        QVERIFY(badRes.config->mobile.directListen.isEmpty());
        QVERIFY(badRes.config->mobile.directAdvertise.isEmpty());
        QVERIFY(hasDiagCode(badRes.diagnostics, QStringLiteral("config.field.invalid")));
        QVERIFY(hasDiagCode(badRes.diagnostics, QStringLiteral("config.key.unknown")));

        QCOMPARE(Detail::resolveEffectiveRelayUrl(
                     QStringLiteral("wss://env.example.com"),
                     QStringLiteral("wss://cfg.example.com"),
                     QStringLiteral("wss://file.example.com")),
                 QStringLiteral("wss://env.example.com"));
        QCOMPARE(Detail::resolveEffectiveRelayUrl(
                     QStringLiteral("ws://insecure.example.com"),
                     QStringLiteral("wss://cfg.example.com"),
                     QStringLiteral("wss://file.example.com")),
                 QStringLiteral("wss://cfg.example.com"));
        QCOMPARE(Detail::resolveEffectiveRelayUrl(
                     QString(), QString(), QStringLiteral("wss://file.example.com")),
                 QStringLiteral("wss://file.example.com"));
    }

    void testSessionStateWritesPosix0600() {
        GhosttyUnionSession::SessionState state;
        state.version = 1;
        GhosttyUnionSession::SessionWindowState win;
        win.activeTabIndex = 0;
        GhosttyUnionSession::SessionTabState tab;
        tab.root.type = GhosttyUnionSession::SessionSplitNode::Type::Terminal;
        tab.root.paneId = QStringLiteral("11111111-1111-4111-8111-111111111111");
        tab.root.cwd = m_iso.rootPath();
        tab.root.active = true;
        win.tabs.append(tab);
        state.windows.append(win);

        const QString outPath = QDir(m_iso.rootPath()).filePath(QStringLiteral("mode-check-session.json"));
        QVERIFY(GhosttyUnionSession::saveToFile(state, outPath));
#ifndef Q_OS_WIN
        struct stat st {};
        QCOMPARE(::stat(QFile::encodeName(outPath).constData(), &st), 0);
        QCOMPARE(static_cast<unsigned int>(st.st_mode & 0777), 0600u);
#endif
        const auto reloaded = GhosttyUnionSession::loadFromFile(outPath);
        QVERIFY(reloaded.has_value());
        QCOMPARE(reloaded->version, 1);
    }

    void testQrCodeEncoderMatrixAndQuietZone() {
        const QString uri = QStringLiteral(
            "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com%2Fv1%2Frelay"
            "&admit=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
            "&pub=BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"
            "&secret=CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"
            "&name=dev-workstation");
        const QrMatrix m = encodeQrText(uri);
        QVERIFY(m.isValid());
        QCOMPARE(m.size, 4 * m.version + 17);
        QVERIFY(checkFinderAt(m, 0, 0));
        QVERIFY(checkFinderAt(m, m.size - 7, 0));
        QVERIFY(checkFinderAt(m, 0, m.size - 7));
        QVERIFY(m.at(8, m.size - 8)); // mandatory dark module
        for (int i = 8; i < m.size - 8; ++i) {
            QCOMPARE(m.at(i, 6), (i % 2) == 0);
            QCOMPARE(m.at(6, i), (i % 2) == 0);
        }
        const uint16_t fmt = qrFormatInfoBits(m.ecc, m.mask);
        QCOMPARE(m.at(8, 0), ((fmt >> 0) & 1u) != 0);
        QCOMPARE(m.at(m.size - 1, 8), ((fmt >> 0) & 1u) != 0);
        QVERIFY(!encodeQrByteMode(QByteArray(1200, 'A')).isValid());

        QImage img(400, 400, QImage::Format_ARGB32);
        img.fill(Qt::black);
        QPainter p(&img);
        paintQrCode(p, QRectF(0, 0, 400, 400), m);
        p.end();
        // Verify light quiet-zone margin drawn around matrix.
        QCOMPARE(img.pixelColor(200, 200).isValid(), true);
        const int totalModules = m.size + 8;
        const int modSize = std::max(1, 400 / totalModules);
        const int drawn = modSize * totalModules;
        const int ox = (400 - drawn) / 2;
        const int oy = (400 - drawn) / 2;
        QCOMPARE(img.pixelColor(ox + 1, oy + 1), QColor(0xFA, 0xF9, 0xF5));
    }

    void testLocalEmbeddedParityAndLeaseGatingAndSnapshotSwap() {
        TerminalWidget embedded(m_iso.rootPath(), nullptr, /*startShell=*/false);
        QVERIFY(!embedded.isDaemonBacked());
        QCOMPARE(embedded.backend()->kind(), TerminalBackend::Kind::LocalEmbedded);

        TerminalWidget term(m_iso.rootPath(), nullptr, /*startShell=*/false);
        auto *fake = new FakeDaemonBackend(&term);
        term.attachDaemonBackend(fake);
        term.resize(800, 480);
        QVERIFY(term.isDaemonBacked());

        QSignalSpy discSpy(&term, &TerminalWidget::daemonDisconnected);
        QSignalSpy exitSpy(&term, &TerminalWidget::exited);

        // VT device query (DA1) during feedVtBytes must never emit output on daemon-backed pane.
        term.feedVtBytes(QByteArrayLiteral("\x1b[chello"));
        QVERIFY(fake->written.isEmpty());
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("hello")));

        // Lease to Mobile at 52x30 and verify all write paths + resize are gated.
        fake->setLeased(true, 52, 30, QStringLiteral("dev-1"));
        QVERIFY(term.isMobileLeased());
        QVERIFY(term.handoffBanner()->isLeasedVisible());
        QVERIFY(term.handoffBanner()->statusText().contains(QStringLiteral("Pull Back")));
        QCOMPARE(term.handoffBanner()->focusPolicy(), Qt::NoFocus);
        QCOMPARE(term.leasedMobileDimensions(), QSize(52, 30));

        const int resizesBefore = fake->resizeCalls;
        QKeyEvent keyEv(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
        QCoreApplication::sendEvent(&term, &keyEv);
        term.executeTerminalAction(GhosttyUnionKeybinds::ActionId::WordErase);
        term.pasteText(QStringLiteral("echo test\n"));
        QString rejectReason;
        QVERIFY(!term.insertSavedCommand(QStringLiteral("ls"), &rejectReason));
        QMimeData mime;
        mime.setText(QStringLiteral("drop"));
        QDragEnterEvent dragEv(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &dragEv);
        QVERIFY(!dragEv.isAccepted());
        QDropEvent dropEv(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &dropEv);
        term.resize(1000, 600);
        QTest::qWait(40);
        QVERIFY(fake->written.isEmpty());
        QCOMPARE(fake->resizeCalls, resizesBefore);

        // Pull Back requests forced lease acquire.
        term.handoffBanner()->pullBackButton()->click();
        QCOMPARE(fake->acquireCalls, 1);
        QVERIFY(fake->lastAcquireForce);

        // FormatterVt snapshot swap replaces terminal cleanly and suppresses DA1 reply.
        term.applySnapshotSwap(1, QByteArrayLiteral("\x1b[cSNAPSHOT_OK"));
        QVERIFY(fake->written.isEmpty());
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("SNAPSHOT_OK")));

        // Disconnect emits daemonDisconnected (not exited) and fails closed isEchoOffCanonical() == true.
        fake->setDisconnected();
        QCOMPARE(discSpy.count(), 1);
        QCOMPARE(exitSpy.count(), 0);
        QCOMPARE(fake->isEchoOffCanonical(), true);
    }

    void testLeasedClosePromptOverridesConfirmTabCloseFalse() {
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults());
        cfg->window.confirmTabClose = false;
        cfg->window.confirmWindowCloseSession = false;

        bool stopCalled = false;
        bool detachOnly = false;
        MainWindow mw(m_iso.rootPath(), nullptr, std::nullopt, std::nullopt, cfg);
        mw.resize(900, 600);
        mw.show();
        QVERIFY(QTest::qWaitForWindowExposed(&mw));
        mw.openMobilePairDialog();
        QVERIFY(mw.isAnyModalVisible());
        QVERIFY(mw.shouldYieldShortcutDispatch());
        mw.mobilePairDialog()->dismiss();
        QVERIFY(!mw.isAnyModalVisible());

        // Attach fake daemon-backed mobile-leased terminal inside bare TerminalWidget* splitter leaf.
        auto *pane = mw.findChild<TerminalTabPane *>();
        QVERIFY(pane != nullptr);
        TerminalWidget *leaf = pane->activeTerminal();
        QVERIFY(leaf != nullptr);
        auto *fake = new FakeDaemonBackend(leaf);
        fake->m_stopCalledOut = &stopCalled;
        fake->m_detachOnlyOut = &detachOnly;
#ifndef Q_OS_WIN
        QTRY_VERIFY(leaf->findChild<QSocketNotifier *>() != nullptr);
#else
        QTRY_VERIFY(leaf->backend() && leaf->backend()->isActive());
#endif
        leaf->attachDaemonBackend(fake);
#ifndef Q_OS_WIN
        QVERIFY(leaf->findChild<QSocketNotifier *>() == nullptr);
#endif
        fake->setLeased(true, 48, 24, QStringLiteral("phone-a"));

        // Verify splitter leaf remains bare TerminalWidget*.
        auto *splitter = pane->findChild<QSplitter *>();
        QVERIFY(splitter != nullptr);
        QCOMPARE(qobject_cast<TerminalWidget *>(splitter->widget(0)), leaf);

        // Trigger tab close even though confirm_tab_close = false -> must open LeasedCloseModal.
        auto *tabs = mw.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        Q_EMIT tabs->tabCloseRequested(0);
        QVERIFY(mw.leasedCloseModal() != nullptr);
        QVERIFY(mw.leasedCloseModal()->isVisible());
        QVERIFY(mw.isAnyModalVisible());
        mw.leasedCloseModal()->cancelButton()->click();
        QVERIFY(!mw.leasedCloseModal()->isVisible());
        QCOMPARE(tabs->count(), 1);
        Q_EMIT tabs->tabCloseRequested(0);
        QVERIFY(mw.leasedCloseModal()->isVisible());
        mw.leasedCloseModal()->detachButton()->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(stopCalled);
        QVERIFY(detachOnly);
    }

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(DesktopHandoffUiTest)
#include "desktop_handoff_ui_test.moc"
