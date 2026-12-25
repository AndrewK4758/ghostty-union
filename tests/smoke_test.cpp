#include "KeyMap.h"
#include "MainWindow.h"
#include "PaneHistory.h"
#include "ShellLauncher.h"
#include "ShellProfile.h"
#include "StatsBarWidget.h"
#include "VpnPopupWidget.h"
#include "TerminalLink.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "UpdateChecker.h"

#include <QAbstractButton>
#include <QApplication> // IWYU pragma: keep
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir> // IWYU pragma: keep
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent> // IWYU pragma: keep
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTabBar>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir> // IWYU pragma: keep
#include <QTest>
#include <QToolButton>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include <ghostty/vt.h>

#ifdef __linux__
#include <linux/input-event-codes.h>
#endif
#if GHOSTTY_UNION_USE_KSYSGUARD
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <systemstats/DBusInterface.h>
#include <systemstats/SensorInfo.h>
#endif
#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace {

#if defined(Q_OS_WIN)
constexpr int kLiveShellTimeoutMs = 8000;
#else
constexpr int kLiveShellTimeoutMs = 5000;
#endif
#if defined(Q_OS_MACOS)
constexpr Qt::KeyboardModifiers kPhysicalCtrlMod = Qt::MetaModifier;
constexpr Qt::KeyboardModifiers kNewTabShortcutMods = Qt::ControlModifier;
constexpr Qt::KeyboardModifiers kCloseTabShortcutMods = Qt::ControlModifier;
#else
constexpr Qt::KeyboardModifiers kPhysicalCtrlMod = Qt::ControlModifier;
constexpr Qt::KeyboardModifiers kNewTabShortcutMods = Qt::ControlModifier | Qt::ShiftModifier;
constexpr Qt::KeyboardModifiers kCloseTabShortcutMods = Qt::ControlModifier | Qt::ShiftModifier;
#endif

std::unique_ptr<GhosttyUnionTest::ShellTestIsolation> g_shellIsolation;

#if GHOSTTY_UNION_USE_KSYSGUARD
class FakeKSystemStatsDaemon;

class FakeKSystemStatsAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.ksystemstats1")

public:
    explicit FakeKSystemStatsAdaptor(FakeKSystemStatsDaemon *parent);

public Q_SLOTS:
    KSysGuard::SensorInfoMap allSensors();
    KSysGuard::SensorInfoMap sensors(const QStringList &sensorIds);
    void subscribe(const QStringList &sensorIds);
    void unsubscribe(const QStringList &sensorIds);
    KSysGuard::SensorDataList sensorData(const QStringList &sensorIds);

Q_SIGNALS:
    void newSensorData(const KSysGuard::SensorDataList &sensorData);
    void sensorAdded(const QString &sensorId);
    void sensorRemoved(const QString &sensorId);
    void sensorMetaDataChanged(const KSysGuard::SensorInfoMap &metaData);

private:
    FakeKSystemStatsDaemon *m_daemon = nullptr;
};

class FakeKSystemStatsDaemon final : public QObject {
    Q_OBJECT

public:
    FakeKSystemStatsDaemon(const QString &serviceName, const QString &connName,
                           QObject *parent = nullptr)
        : QObject(parent)
        , m_serviceName(serviceName)
        , m_connName(connName)
        , m_conn(QDBusConnection::connectToBus(QDBusConnection::SessionBus, connName))
        , m_adaptor(new FakeKSystemStatsAdaptor(this)) {
        qDBusRegisterMetaType<KSysGuard::SensorInfo>();
        qDBusRegisterMetaType<KSysGuard::SensorInfoMap>();
        qDBusRegisterMetaType<KSysGuard::SensorData>();
        qDBusRegisterMetaType<KSysGuard::SensorDataList>();
    }

    ~FakeKSystemStatsDaemon() override {
        stop();
    }

    bool start() {
        if (!m_conn.isConnected()) {
            return false;
        }
        if (!m_conn.registerObject(KSysGuard::SystemStats::ObjectPath, this)) {
            return false;
        }
        if (!m_conn.registerService(m_serviceName)) {
            m_conn.unregisterObject(KSysGuard::SystemStats::ObjectPath);
            return false;
        }
        m_started = true;
        return true;
    }

    void stop() {
        if (m_started) {
            m_conn.unregisterObject(KSysGuard::SystemStats::ObjectPath);
            m_conn.unregisterService(m_serviceName);
            m_started = false;
        }
        if (!m_connName.isEmpty()) {
            m_conn = QDBusConnection(QString());
            QDBusConnection::disconnectFromBus(m_connName);
            m_connName.clear();
        }
    }

    void setInitialSensor(const QString &sensorId, const QVariant &value) {
        KSysGuard::SensorInfo info;
        info.name = sensorId;
        info.shortName = sensorId;
        m_sensors.insert(sensorId, info);
        m_values.insert(sensorId, value);
    }

    void registerSensorAndNotify(const QString &sensorId, const QVariant &value) {
        setInitialSensor(sensorId, value);
        if (m_started) {
            Q_EMIT m_adaptor->sensorAdded(sensorId);
        }
    }

    void pushSensorData(const KSysGuard::SensorDataList &updates) {
        KSysGuard::SensorDataList subscribedUpdates;
        for (const KSysGuard::SensorData &item : updates) {
            if (m_sensors.contains(item.sensorProperty)) {
                m_values.insert(item.sensorProperty, item.payload);
            }
            if (m_subscribed.contains(item.sensorProperty)) {
                subscribedUpdates.append(item);
            }
        }
        if (m_started && !subscribedUpdates.isEmpty()) {
            Q_EMIT m_adaptor->newSensorData(subscribedUpdates);
        }
    }

    [[nodiscard]] KSysGuard::SensorInfoMap allSensors() const {
        return m_sensors;
    }

    [[nodiscard]] KSysGuard::SensorInfoMap sensors(const QStringList &sensorIds) const {
        KSysGuard::SensorInfoMap out;
        for (const QString &id : sensorIds) {
            if (m_sensors.contains(id)) {
                out.insert(id, m_sensors.value(id));
            }
        }
        return out;
    }

    void subscribe(const QStringList &sensorIds) {
        for (const QString &id : sensorIds) {
            if (m_sensors.contains(id)) {
                m_subscribed.insert(id);
            }
        }
    }

    void unsubscribe(const QStringList &sensorIds) {
        for (const QString &id : sensorIds) {
            m_subscribed.remove(id);
        }
    }

    [[nodiscard]] KSysGuard::SensorDataList sensorData(const QStringList &sensorIds) const {
        KSysGuard::SensorDataList out;
        for (const QString &id : sensorIds) {
            if (m_values.contains(id)) {
                out.append(KSysGuard::SensorData(id, m_values.value(id)));
            }
        }
        return out;
    }

    [[nodiscard]] QSet<QString> subscribedIds() const { return m_subscribed; }

private:
    QString m_serviceName;
    QString m_connName;
    QDBusConnection m_conn;
    FakeKSystemStatsAdaptor *m_adaptor = nullptr;
    KSysGuard::SensorInfoMap m_sensors;
    QHash<QString, QVariant> m_values;
    QSet<QString> m_subscribed;
    bool m_started = false;
};

FakeKSystemStatsAdaptor::FakeKSystemStatsAdaptor(FakeKSystemStatsDaemon *parent)
    : QDBusAbstractAdaptor(parent)
    , m_daemon(parent) {
}

KSysGuard::SensorInfoMap FakeKSystemStatsAdaptor::allSensors() {
    return m_daemon ? m_daemon->allSensors() : KSysGuard::SensorInfoMap{};
}

KSysGuard::SensorInfoMap FakeKSystemStatsAdaptor::sensors(const QStringList &sensorIds) {
    return m_daemon ? m_daemon->sensors(sensorIds) : KSysGuard::SensorInfoMap{};
}

void FakeKSystemStatsAdaptor::subscribe(const QStringList &sensorIds) {
    if (m_daemon) {
        m_daemon->subscribe(sensorIds);
    }
}

void FakeKSystemStatsAdaptor::unsubscribe(const QStringList &sensorIds) {
    if (m_daemon) {
        m_daemon->unsubscribe(sensorIds);
    }
}

KSysGuard::SensorDataList FakeKSystemStatsAdaptor::sensorData(const QStringList &sensorIds) {
    return m_daemon ? m_daemon->sensorData(sensorIds) : KSysGuard::SensorDataList{};
}
#endif
class GhosttyUnionSmokeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    [[maybe_unused]] static void initTestCase() {
        g_shellIsolation = std::make_unique<GhosttyUnionTest::ShellTestIsolation>();
        QVERIFY(g_shellIsolation->activate());
#if defined(Q_OS_WIN)
        ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    }

    [[maybe_unused]] static void cleanupTestCase() {
        if (g_shellIsolation) {
            g_shellIsolation->restore();
            g_shellIsolation.reset();
        }
    }

    [[maybe_unused]] static void testKeyEncoderSequences() {
        GhosttyKeyEncoder enc = nullptr;
        GhosttyKeyEvent ev = nullptr;
        QCOMPARE(ghostty_key_encoder_new(nullptr, &enc), GHOSTTY_SUCCESS);
        QCOMPARE(ghostty_key_event_new(nullptr, &ev), GHOSTTY_SUCCESS);

        auto encodeEvent = [&](GhosttyKittyKeyFlags kittyFlags,
                               const QKeyEvent &qev,
                               GhosttyKeyAction action = GHOSTTY_KEY_ACTION_PRESS) -> QByteArray {
            constexpr bool altEsc = true;
            constexpr GhosttyOptionAsAlt optAsAlt = GHOSTTY_OPTION_AS_ALT_TRUE;
            ghostty_key_encoder_set(enc, GHOSTTY_KEY_ENCODER_OPT_ALT_ESC_PREFIX, &altEsc);
            ghostty_key_encoder_set(enc, GHOSTTY_KEY_ENCODER_OPT_MACOS_OPTION_AS_ALT, &optAsAlt);
            ghostty_key_encoder_set(enc, GHOSTTY_KEY_ENCODER_OPT_KITTY_FLAGS, &kittyFlags);

            QByteArray utf8Storage;
            GhosttyUnionKeyMap::populateGhosttyKeyEvent(
                ev, &qev, action, utf8Storage, GhosttyUnionShell::TargetOs::Linux);

            uint8_t buf[128];
            size_t len = 0;
            if (ghostty_key_encoder_encode(enc, ev, buf, sizeof(buf), &len) != GHOSTTY_SUCCESS) {
                return QByteArrayLiteral("<ENCODE_ERROR>");
            }
            return {reinterpret_cast<const char *>(buf), static_cast<qsizetype>(len)};
        };

        auto encodeQt = [&](GhosttyKittyKeyFlags kittyFlags,
                            int qtKey,
                            Qt::KeyboardModifiers mods,
                            const QString &text,
                            quint32 nativeScanCode = 0,
                            quint32 nativeVirtualKey = 0,
                            quint32 nativeModifiers = 0) -> QByteArray {
            const QKeyEvent qev(QEvent::KeyPress, qtKey, mods,
                                nativeScanCode, nativeVirtualKey, nativeModifiers, text);
            return encodeEvent(kittyFlags, qev);
        };

        constexpr GhosttyKittyKeyFlags kfLegacy = GHOSTTY_KITTY_KEY_DISABLED;
        constexpr GhosttyKittyKeyFlags kfDisambiguate = GHOSTTY_KITTY_KEY_DISAMBIGUATE;
        constexpr GhosttyKittyKeyFlags kfAlt = GHOSTTY_KITTY_KEY_DISAMBIGUATE | GHOSTTY_KITTY_KEY_REPORT_ALTERNATES;
        constexpr GhosttyKittyKeyFlags kfAll = GHOSTTY_KITTY_KEY_ALL;

        // Basic keys & legacy compatibility
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::NoModifier, QStringLiteral("a")), QByteArray("a"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_C, Qt::ControlModifier, QStringLiteral("\x03")), QByteArray("\x03"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")), QByteArray("\r"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Up, Qt::NoModifier, QString()), QByteArray("\x1b[A"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Backtab, Qt::ShiftModifier, QString()), QByteArray("\x1b[Z"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Backspace, Qt::NoModifier, QStringLiteral("\x7f")), QByteArray("\x7f"));

        // Shift+uppercase letters across legacy and Kitty keyboard protocol flags
        for (const GhosttyKittyKeyFlags kf : {kfLegacy, kfDisambiguate, kfAlt}) {
            QCOMPARE(encodeQt(kf, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("A")), QByteArray("A"));
            QCOMPARE(encodeQt(kf, Qt::Key_Z, Qt::ShiftModifier, QStringLiteral("Z")), QByteArray("Z"));
        }
        QCOMPARE(encodeQt(kfAll, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("A")),
                 QByteArray("\x1b[97:65;2;65u"));

        // Shifted digits & punctuation (regression for unshiftedCodepoint + consumed Shift)
        for (const GhosttyKittyKeyFlags kf : {kfLegacy, kfDisambiguate, kfAlt}) {
            QCOMPARE(encodeQt(kf, Qt::Key_Exclam, Qt::ShiftModifier, QStringLiteral("!")), QByteArray("!"));
            QCOMPARE(encodeQt(kf, Qt::Key_Underscore, Qt::ShiftModifier, QStringLiteral("_")), QByteArray("_"));
            QCOMPARE(encodeQt(kf, Qt::Key_Question, Qt::ShiftModifier, QStringLiteral("?")), QByteArray("?"));
            QCOMPARE(encodeQt(kf, Qt::Key_AsciiTilde, Qt::ShiftModifier, QStringLiteral("~")), QByteArray("~"));
        }
        QCOMPARE(encodeQt(kfAll, Qt::Key_Exclam, Qt::ShiftModifier, QStringLiteral("!")),
                 QByteArray("\x1b[49:33;2;33u"));

        // CapsLock & CapsLock+Shift (XKB Lock bit 0x02)
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::NoModifier, QStringLiteral("A"), 0, 0, 0x02u), QByteArray("A"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_A, Qt::NoModifier, QStringLiteral("A"), 0, 0, 0x02u), QByteArray("A"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("a"), 0, 0, 0x02u), QByteArray("a"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("a"), 0, 0, 0x02u), QByteArray("a"));

        // Shift+Space / Shift+Tab / Shift+Return
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Space, Qt::ShiftModifier, QStringLiteral(" ")), QByteArray(" "));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_Space, Qt::ShiftModifier, QStringLiteral(" ")), QByteArray("\x1b[32;2u"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_Backtab, Qt::ShiftModifier, QString()), QByteArray("\x1b[9;2u"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_Return, Qt::ShiftModifier, QStringLiteral("\r")), QByteArray("\x1b[13;2u"));

        // Ctrl+Shift, Ctrl+Space, Alt+Shift, Super
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_AsciiCircum, Qt::ControlModifier | Qt::ShiftModifier, QStringLiteral("\x1e")),
                 QByteArray("\x1e"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Underscore, Qt::ControlModifier | Qt::ShiftModifier, QStringLiteral("\x1f")),
                 QByteArray("\x1f"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Space, Qt::ControlModifier, QString()), QByteArray("\x00", 1));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::AltModifier, QString()), QByteArray("\x1b" "a"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::AltModifier | Qt::ShiftModifier, QStringLiteral("A")),
                 QByteArray("\x1b" "A"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Greater, Qt::AltModifier | Qt::ShiftModifier, QStringLiteral(">")),
                 QByteArray("\x1b>"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::MetaModifier, QStringLiteral("a")), QByteArray());
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_A, Qt::MetaModifier, QStringLiteral("a")), QByteArray("\x1b[97;9u"));

        // Keypad mapping: NumLock ON vs NumLock OFF (even when evdev scancode is KEY_KP7)
#ifdef __linux__
        constexpr quint32 kp7Scan = KEY_KP7 + 8;
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_7, kp7Scan, Qt::KeypadModifier), GHOSTTY_KEY_NUMPAD_7);
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_7, Qt::KeypadModifier, QStringLiteral("7"), kp7Scan, 0, 0x10u),
                 QByteArray("7"));
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Home, kp7Scan, Qt::KeypadModifier), GHOSTTY_KEY_NUMPAD_HOME);
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Home, Qt::KeypadModifier, QString(), kp7Scan, 0, 0),
                 QByteArray("\x1b[H"));

        // Linux XKB/evdev scancodes (modifiers, international, F13-F24, system, media, clipboard)
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Shift, KEY_LEFTSHIFT + 8), GHOSTTY_KEY_SHIFT_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Shift, KEY_RIGHTSHIFT + 8), GHOSTTY_KEY_SHIFT_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Control, KEY_LEFTCTRL + 8), GHOSTTY_KEY_CONTROL_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Control, KEY_RIGHTCTRL + 8), GHOSTTY_KEY_CONTROL_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Alt, KEY_LEFTALT + 8), GHOSTTY_KEY_ALT_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Alt, KEY_RIGHTALT + 8), GHOSTTY_KEY_ALT_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Meta, KEY_LEFTMETA + 8), GHOSTTY_KEY_META_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Meta, KEY_RIGHTMETA + 8), GHOSTTY_KEY_META_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Less, KEY_102ND + 8), GHOSTTY_KEY_INTL_BACKSLASH);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F13, KEY_F13 + 8), GHOSTTY_KEY_F13);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F24, KEY_F24 + 8), GHOSTTY_KEY_F24);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Print, KEY_SYSRQ + 8), GHOSTTY_KEY_PRINT_SCREEN);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_ScrollLock, KEY_SCROLLLOCK + 8), GHOSTTY_KEY_SCROLL_LOCK);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Pause, KEY_PAUSE + 8), GHOSTTY_KEY_PAUSE);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_VolumeUp, KEY_VOLUMEUP + 8), GHOSTTY_KEY_AUDIO_VOLUME_UP);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Copy, KEY_COPY + 8), GHOSTTY_KEY_COPY);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Paste, KEY_PASTE + 8), GHOSTTY_KEY_PASTE);
#endif
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Enter, 0), GHOSTTY_KEY_NUMPAD_ENTER);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Plus, 0, Qt::KeypadModifier), GHOSTTY_KEY_NUMPAD_ADD);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F13, 0), GHOSTTY_KEY_F13);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F25, 0), GHOSTTY_KEY_F25);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Print, 0), GHOSTTY_KEY_PRINT_SCREEN);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_ScrollLock, 0), GHOSTTY_KEY_SCROLL_LOCK);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Pause, 0), GHOSTTY_KEY_PAUSE);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Help, 0), GHOSTTY_KEY_HELP);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_AltGr, 0), GHOSTTY_KEY_ALT_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Super_L, 0, Qt::NoModifier, 0,
                                              GhosttyUnionShell::TargetOs::Linux),
                 GHOSTTY_KEY_META_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Super_R, 0, Qt::NoModifier, 0,
                                              GhosttyUnionShell::TargetOs::Linux),
                 GHOSTTY_KEY_META_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_MediaPlay, 0), GHOSTTY_KEY_MEDIA_PLAY_PAUSE);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Copy, 0), GHOSTTY_KEY_COPY);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Cut, 0), GHOSTTY_KEY_CUT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Paste, 0), GHOSTTY_KEY_PASTE);

        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_SHIFT_LEFT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_SHIFT_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_CONTROL_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_ALT_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_META_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_CAPS_LOCK));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_NUM_LOCK));
        QVERIFY(!GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_A));

        ghostty_key_event_free(ev);
        ghostty_key_encoder_free(enc);
    }

    [[maybe_unused]] static void testStatsBarLiveSensors() {
#if GHOSTTY_UNION_USE_KSYSGUARD
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) {
            QSKIP("Session D-Bus is not available in this environment");
        }
        const QString serviceName = KSysGuard::SystemStats::ServiceName;
        auto *busIface = bus.interface();
        const bool registered = busIface && busIface->isServiceRegistered(serviceName).value();
        const QDBusMessage listMsg = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("/org/freedesktop/DBus"),
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("ListActivatableNames"));
        const QDBusReply<QStringList> activatable = bus.call(listMsg);
        const bool isActivatable = activatable.isValid() && activatable.value().contains(serviceName);
        if (!registered && !isActivatable) {
            QSKIP("ksystemstats D-Bus service is not installed or activatable in this environment");
        }
#endif
        StatsBarWidget bar;
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QCOMPARE(bar.height(), 74);

        const QStringList procNvidia = StatsBarWidget::readConnectedNvidiaModelsFromProc();
        if (!procNvidia.isEmpty()) {
            QTRY_COMPARE_WITH_TIMEOUT(bar.gpuCardCount(), static_cast<int>(procNvidia.size()), 3000);
            QVERIFY(!bar.gpuTags().contains(QLatin1String("GPU0")));
        } else {
            QVERIFY(bar.gpuCardCount() >= 1);
        }
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts().size() == 4 + bar.gpuCardCount(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!bar.summaryTexts()[0].contains(QLatin1String("--%")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!bar.summaryTexts()[1].contains(QLatin1String("--%")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts()[1].contains(QLatin1Char('G')), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.historySampleCount() >= 1, 5000);

        qInfo() << "StatsBar GPUs:" << bar.gpuTags()
                << "sample:" << bar.summaryTexts()
                << "samples=" << bar.historySampleCount();

        bar.setSensorsEnabled(false);
        bar.setSensorsEnabled(true);
    }

#if GHOSTTY_UNION_USE_KSYSGUARD
    [[maybe_unused]] static void testStatsBarDbusServiceRestartRecovery() {
        if (!QDBusConnection::sessionBus().isConnected()) {
            QSKIP("Session D-Bus is not available in this environment");
        }

        const QString testService =
            QStringLiteral("org.kde.ksystemstats1.ghostty_union_test_%1")
                .arg(QCoreApplication::applicationPid());
        const double gib = 1024.0 * 1024.0 * 1024.0;

        // 1. Construct StatsBarWidget before daemon registers (invalid interface recovery)
        StatsBarWidget bar(nullptr, testService);
        bar.setDbusDisconnectGraceMsForTesting(300);
        bar.resize(1200, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QVERIFY(bar.summaryTexts()[0].contains(QLatin1String("--%")));

        auto daemon1 = std::make_unique<FakeKSystemStatsDaemon>(
            testService, QStringLiteral("ghostty_union_test_conn_1"));
        daemon1->setInitialSensor(QStringLiteral("cpu/all/usage"), 23.0);
        daemon1->setInitialSensor(QStringLiteral("cpu/all/maximumTemperature"), 51.0);
        daemon1->setInitialSensor(QStringLiteral("memory/physical/used"), 8.0 * gib);
        daemon1->setInitialSensor(QStringLiteral("memory/physical/total"), 32.0 * gib);
        daemon1->setInitialSensor(QStringLiteral("memory/physical/usedPercent"), 25.0);
        QVERIFY(daemon1->start());

        QTRY_VERIFY_WITH_TIMEOUT(daemon1->subscribedIds().contains(QStringLiteral("cpu/all/usage")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU 23% · 51°C"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[1], QStringLiteral("RAM 8.0G · 25%"), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.historySampleCount() >= 1, 3000);

        // 2. Fast restart within Option A grace window (no flicker + auto re-subscribe)
        daemon1.reset();
        QTest::qWait(80);
        QCOMPARE(bar.summaryTexts()[0], QStringLiteral("CPU 23% · 51°C"));

        auto daemon2 = std::make_unique<FakeKSystemStatsDaemon>(
            testService, QStringLiteral("ghostty_union_test_conn_2"));
        daemon2->setInitialSensor(QStringLiteral("cpu/all/usage"), 67.0);
        // Intentionally omit cpu/all/maximumTemperature initially to test late sensorAdded recovery
        daemon2->setInitialSensor(QStringLiteral("memory/physical/used"), 16.0 * gib);
        daemon2->setInitialSensor(QStringLiteral("memory/physical/total"), 32.0 * gib);
        daemon2->setInitialSensor(QStringLiteral("memory/physical/usedPercent"), 50.0);
        QVERIFY(daemon2->start());

        QTRY_VERIFY_WITH_TIMEOUT(daemon2->subscribedIds().contains(QStringLiteral("cpu/all/usage")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(daemon2->subscribedIds().contains(QStringLiteral("memory/physical/usedPercent")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts()[0].startsWith(QStringLiteral("CPU 67% · ")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[1], QStringLiteral("RAM 16.0G · 50%"), 3000);

        daemon2->pushSensorData({
            {QStringLiteral("cpu/all/usage"), 82.0},
        });
        QTRY_VERIFY_WITH_TIMEOUT(bar.summaryTexts()[0].startsWith(QStringLiteral("CPU 82% · ")), 3000);

        // 3. Late sensorAdded after restart triggers re-subscription and display update
        daemon2->registerSensorAndNotify(QStringLiteral("cpu/all/maximumTemperature"), 91.0);
        QTRY_VERIFY_WITH_TIMEOUT(
            daemon2->subscribedIds().contains(QStringLiteral("cpu/all/maximumTemperature")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU 82% · 91°C"), 3000);

        // 4. Disconnect exceeding Option A grace period clears stale readings and stops history flatline
        daemon2.reset();
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU --% · --°C"), 3000);
        const int samplesAtDisconnect = bar.historySampleCount();
        QTest::qWait(1200);
        QCOMPARE(bar.historySampleCount(), samplesAtDisconnect);

        // 5. Restart while hidden/minimized stays unsubscribed until re-enabled
        bar.setSensorsEnabled(false);
        auto daemon3 = std::make_unique<FakeKSystemStatsDaemon>(
            testService, QStringLiteral("ghostty_union_test_conn_3"));
        daemon3->setInitialSensor(QStringLiteral("cpu/all/usage"), 44.0);
        daemon3->setInitialSensor(QStringLiteral("cpu/all/maximumTemperature"), 61.0);
        QVERIFY(daemon3->start());

        QTest::qWait(150);
        QVERIFY(daemon3->subscribedIds().isEmpty());

        bar.setSensorsEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(daemon3->subscribedIds().contains(QStringLiteral("cpu/all/usage")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(bar.summaryTexts()[0], QStringLiteral("CPU 44% · 61°C"), 3000);
    }
#endif

    [[maybe_unused]] static void testStatsBarLinuxProcParsers() {
        // 1. /proc/stat (excludes guest/guest_nice already counted in user/nice)
        quint64 idle = 0;
        quint64 total = 0;
        const QByteArray procStatSample =
            "cpu  100 20 30 800 50 10 5 5 999 888\n"
            "cpu0 50 10 15 400 25 5 2 2 0 0\n";
        QVERIFY(StatsBarWidget::parseLinuxProcStat(procStatSample, idle, total));
        QCOMPARE(idle, quint64{850});   // idle(800) + iowait(50)
        QCOMPARE(total, quint64{1020}); // 100+20+30+800+50+10+5+5

        QVERIFY(!StatsBarWidget::parseLinuxProcStat(QByteArray("cpu0 1 2 3 4\n"), idle, total));
        QVERIFY(!StatsBarWidget::parseLinuxProcStat(QByteArray("cpu 1 2 3\n"), idle, total));
        QVERIFY(!StatsBarWidget::parseLinuxProcStat(QByteArray("cpu 0 0 0 0\n"), idle, total));

        // 2. /proc/meminfo (MemAvailable preferred, fallback to MemFree+Buffers+Cached)
        quint64 usedBytes = 0;
        quint64 totalBytes = 0;
        const QByteArray meminfoSample =
            "MemTotal:       16384000 kB\n"
            "MemFree:         2000000 kB\n"
            "MemAvailable:    6144000 kB\n"
            "Buffers:          500000 kB\n"
            "Cached:          3000000 kB\n";
        QVERIFY(StatsBarWidget::parseLinuxMeminfo(meminfoSample, usedBytes, totalBytes));
        QCOMPARE(totalBytes, quint64{16384000} * 1024ULL);
        QCOMPARE(usedBytes, quint64{10240000} * 1024ULL);

        const QByteArray meminfoFallback =
            "MemTotal:       8000000 kB\n"
            "MemFree:        1000000 kB\n"
            "Buffers:         500000 kB\n"
            "Cached:         1500000 kB\n";
        QVERIFY(StatsBarWidget::parseLinuxMeminfo(meminfoFallback, usedBytes, totalBytes));
        QCOMPARE(totalBytes, quint64{8000000} * 1024ULL);
        QCOMPARE(usedBytes, quint64{5000000} * 1024ULL);

        QVERIFY(!StatsBarWidget::parseLinuxMeminfo(QByteArray("MemFree: 100 kB\n"), usedBytes, totalBytes));

        // 3. /proc/net/dev (sums physical interfaces, skips loopback/virtual/VPN, handles no space after colon)
        quint64 rxBytes = 0;
        quint64 txBytes = 0;
        const QByteArray netDevSample =
            "Inter-|   Receive                                                |  Transmit\n"
            " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
            "    lo: 9999999 100 0 0 0 0 0 0 9999999 100 0 0 0 0 0 0\n"
            "docker0: 555555 10 0 0 0 0 0 0 555555 10 0 0 0 0 0 0\n"
            "   wg0: 777777 10 0 0 0 0 0 0 777777 10 0 0 0 0 0 0\n"
            "enp3s0:123456789012 500 0 0 0 0 0 0 98765432109 400 0 0 0 0 0 0\n"
            " wlan0: 1000 5 0 0 0 0 0 0 2000 6 0 0 0 0 0 0\n";
        QVERIFY(StatsBarWidget::parseLinuxProcNetDev(netDevSample, rxBytes, txBytes));
        QCOMPARE(rxBytes, quint64{123456789012ULL + 1000ULL});
        QCOMPARE(txBytes, quint64{98765432109ULL + 2000ULL});
        QVERIFY(!StatsBarWidget::parseLinuxProcNetDev(QByteArray("lo: 1 0 0 0 0 0 0 0 2 0 0 0 0 0 0 0\n"),
                                                      rxBytes, txBytes));

        // 4. /sys/class/thermal CPU temperature preference + bounds filtering
        QTemporaryDir tmpThermal;
        QVERIFY(tmpThermal.isValid());
        auto writeZone = [&](const QString &name, const QByteArray &type, const QByteArray &temp) {
            QDir(tmpThermal.path()).mkpath(name);
            QFile tf(tmpThermal.filePath(name + QStringLiteral("/type")));
            QVERIFY(tf.open(QIODevice::WriteOnly));
            tf.write(type);
            QFile vf(tmpThermal.filePath(name + QStringLiteral("/temp")));
            QVERIFY(vf.open(QIODevice::WriteOnly));
            vf.write(temp);
        };
        writeZone(QStringLiteral("thermal_zone0"), "acpitz\n", "71000\n");
        writeZone(QStringLiteral("thermal_zone1"), "x86_pkg_temp\n", "54250\n");
        writeZone(QStringLiteral("thermal_zone2"), "cpu-bad\n", "999000\n");
        double tempC = 0.0;
        QVERIFY(StatsBarWidget::readLinuxCpuTempCelsius(tempC, tmpThermal.path()));
        QCOMPARE(tempC, 54.25);

        QTemporaryDir emptyThermal;
        QVERIFY(emptyThermal.isValid());
        QVERIFY(!StatsBarWidget::readLinuxCpuTempCelsius(tempC, emptyThermal.path()));
    }

    [[maybe_unused]] static void testStatsBarPrivateAndPublicIps() {
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("203.0.113.42\n")),
                 QStringLiteral("203.0.113.42"));
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray(" 1.1.1.1 ")),
                 QStringLiteral("1.1.1.1"));
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("192.168.1.10")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("10.0.0.1")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("172.20.20.20")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("127.0.0.1")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("2001:db8::1")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray("<html>502</html>")), QString());
        QCOMPARE(StatsBarWidget::parsePublicIpv4Response(QByteArray(128, '1')), QString());

        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("lo")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("docker0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("br-154dd75b2740")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("veth123")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("home-lan")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wg0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wg-andrew")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("tun0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("utun0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("ppp0")));
        QVERIFY(StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("tailscale0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wlan0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("wlp2s0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("eth0")));
        QVERIFY(!StatsBarWidget::isVirtualOrTunnelInterface(QStringLiteral("enp3s0")));

        StatsBarWidget bar;
        bar.resize(1200, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QCOMPARE(bar.height(), 74);

        bar.setPublicIpForTesting(QStringLiteral("203.0.113.42"));
        QCOMPARE(bar.publicIp(), QStringLiteral("203.0.113.42"));

        const int gpuCount = bar.gpuCardCount();
        QVERIFY(gpuCount >= 1);
        const QStringList summaries = bar.summaryTexts();
        QCOMPARE(summaries.size(), 4 + gpuCount);
        const int netIdx = 2 + gpuCount;
        const int vpnIdx = 3 + gpuCount;
        QVERIFY(summaries[netIdx].contains(QLatin1String("PRI ")));
        QVERIFY(summaries[netIdx].contains(QLatin1String("PUB 203.0.113.42")));

        QVERIFY(bar.layout() != nullptr);
        QWidget *netCard = bar.layout()->itemAt(netIdx) ? bar.layout()->itemAt(netIdx)->widget() : nullptr;
        QVERIFY(netCard != nullptr);
        QCOMPARE(netCard->height(), 64);

        QWidget *vpnCard = bar.layout()->itemAt(vpnIdx) ? bar.layout()->itemAt(vpnIdx)->widget() : nullptr;
        QVERIFY(vpnCard != nullptr);
        QCOMPARE(vpnCard->height(), 64);

        if (!bar.privateIp().isEmpty()) {
            QApplication::clipboard()->setText(QStringLiteral("stale"));
            QTest::mouseClick(netCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 6));
            QCOMPARE(QApplication::clipboard()->text(), bar.privateIp());
        } else {
            QVERIFY(summaries[netIdx].contains(QLatin1String("PRI offline")));
        }

        QApplication::clipboard()->setText(QStringLiteral("stale"));
        QTest::mouseClick(netCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("203.0.113.42"));

        if (!bar.vpnIp().isEmpty()) {
            QVERIFY(!bar.vpnInterface().isEmpty());
            QCOMPARE(summaries[vpnIdx], QStringLiteral("VPN %1").arg(bar.vpnIp()));
        } else {
            QCOMPARE(summaries[vpnIdx], QStringLiteral("VPN off"));
        }
        QVERIFY(bar.vpnPopup() != nullptr);
        QTest::mouseClick(vpnCard, Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QVERIFY(bar.vpnPopup()->isVisible());
        bar.vpnPopup()->hide();
    }

    [[maybe_unused]] static void testStatsBarDynamicVpnDetection() {
        QTemporaryDir sysfsDir;
        QVERIFY(sysfsDir.isValid());
        const QDir root(sysfsDir.path());

        auto writeMockFile = [&](const QString &relPath, const QByteArray &content) {
            const QString fullPath = root.filePath(relPath);
            QVERIFY(QDir().mkpath(QFileInfo(fullPath).absolutePath()));
            QFile f(fullPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(f.write(content), content.size());
        };

        writeMockFile(QStringLiteral("wg-andrew/uevent"), "DEVTYPE=wireguard\nINTERFACE=wg-andrew\nIFINDEX=17\n");
        writeMockFile(QStringLiteral("btg/uevent"), "DEVTYPE=wireguard\nINTERFACE=btg\nIFINDEX=18\n");
        writeMockFile(QStringLiteral("wlan0/uevent"), "DEVTYPE=wlan\nINTERFACE=wlan0\nIFINDEX=4\n");
        writeMockFile(QStringLiteral("corp-vpn/tun_flags"), "0x1001\n");

        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("wg-andrew"), sysfsDir.path()),
                 QStringLiteral("wireguard"));
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("btg"), sysfsDir.path()),
                 QStringLiteral("wireguard"));
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("wlan0"), sysfsDir.path()),
                 QStringLiteral("wlan"));
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("missing"), sysfsDir.path()),
                 QString());
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("../etc"), sysfsDir.path()),
                 QString());
        QCOMPARE(StatsBarWidget::readLinuxNetDevType(QStringLiteral("a/b"), sysfsDir.path()),
                 QString());

        QVERIFY(StatsBarWidget::isLinuxTunInterface(QStringLiteral("corp-vpn"), sysfsDir.path()));
        QVERIFY(!StatsBarWidget::isLinuxTunInterface(QStringLiteral("wlan0"), sysfsDir.path()));
        QVERIFY(!StatsBarWidget::isLinuxTunInterface(QStringLiteral("../etc"), sysfsDir.path()));
        QVERIFY(!StatsBarWidget::isLinuxTunInterface(QStringLiteral("a/b"), sysfsDir.path()));

        using Cand = StatsBarWidget::VpnInterfaceCandidate;
        using Info = StatsBarWidget::ActiveVpnInfo;

        // 1. Custom-named Linux WireGuard interfaces (wg-andrew, btg) and priority over generic tun/tailscale
        {
            const QList<Cand> cands = {
                {QStringLiteral("wlan0"), QStringLiteral("wlan0"), QStringLiteral("wlan"), QStringLiteral("10.0.0.50"), true, true, false, false},
                {QStringLiteral("docker0"), QStringLiteral("docker0"), QStringLiteral("bridge"), QStringLiteral("172.17.0.1"), true, true, false, false},
                {QStringLiteral("tun0"), QStringLiteral("tun0"), QStringLiteral("tun"), QStringLiteral("10.8.0.2"), true, true, true, false},
                {QStringLiteral("tailscale0"), QStringLiteral("tailscale0"), QStringLiteral("tun"), QStringLiteral("100.64.0.10"), true, true, true, false},
                {QStringLiteral("wg-andrew"), QStringLiteral("wg-andrew"), QStringLiteral("wireguard"), QStringLiteral("192.168.2.3"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QVERIFY(picked.isActive());
            QCOMPARE(picked.interfaceName, QStringLiteral("wg-andrew"));
            QCOMPARE(picked.ipv4, QStringLiteral("192.168.2.3"));

            // Explicit preferredInterface overrides Tier 1 WireGuard
            const Info prefPicked = StatsBarWidget::selectActiveVpn(cands, QStringLiteral("tailscale0"));
            QCOMPARE(prefPicked.interfaceName, QStringLiteral("tailscale0"));
            QCOMPARE(prefPicked.ipv4, QStringLiteral("100.64.0.10"));
        }

        // 2. Arbitrary Linux WireGuard interface without "wg" prefix (btg with DEVTYPE=wireguard)
        {
            const QList<Cand> cands = {
                {QStringLiteral("btg"), QStringLiteral("btg"), QStringLiteral("wireguard"), QStringLiteral("10.99.0.5"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QCOMPARE(picked.interfaceName, QStringLiteral("btg"));
            QCOMPARE(picked.ipv4, QStringLiteral("10.99.0.5"));
        }

        // 3. London-wg is not blocked by loopback prefix filter
        {
            const QList<Cand> cands = {
                {QStringLiteral("london-wg"), QStringLiteral("london-wg"), QStringLiteral("wireguard"), QStringLiteral("10.44.0.2"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QCOMPARE(picked.interfaceName, QStringLiteral("london-wg"));
            QCOMPARE(picked.ipv4, QStringLiteral("10.44.0.2"));
        }

        // 4. macOS utun3 with valid IPv4 selected; utun0 with link-local or empty IPv4 rejected
        {
            const QList<Cand> cands = {
                {QStringLiteral("lo0"), QStringLiteral("lo0"), QString(), QStringLiteral("127.0.0.1"), true, true, false, true},
                {QStringLiteral("utun0"), QStringLiteral("utun0"), QString(), QString(), true, true, true, false},
                {QStringLiteral("utun1"), QStringLiteral("utun1"), QString(), QStringLiteral("169.254.1.2"), true, true, true, false},
                {QStringLiteral("utun3"), QStringLiteral("utun3"), QString(), QStringLiteral("10.77.0.4"), true, true, true, false},
            };
            const Info picked = StatsBarWidget::selectActiveVpn(cands);
            QCOMPARE(picked.interfaceName, QStringLiteral("utun3"));
            QCOMPARE(picked.ipv4, QStringLiteral("10.77.0.4"));
        }

        // 5. Windows adapters (WireGuard Tunnel, OpenVPN, Tailscale) & exclusions (Hyper-V WSL, Teredo, Docker)
        {
            const QList<Cand> excludedOnly = {
                {QStringLiteral("lo"), QStringLiteral("Loopback Pseudo-Interface 1"), QStringLiteral("Software Loopback Interface"), QStringLiteral("127.0.0.1"), true, true, false, true},
                {QStringLiteral("docker0"), QStringLiteral("docker0"), QString(), QStringLiteral("172.17.0.1"), true, true, false, false},
                {QStringLiteral("br-154dd75b2740"), QStringLiteral("br-154dd75b2740"), QString(), QStringLiteral("172.18.0.1"), true, true, false, false},
                {QStringLiteral("veth123"), QStringLiteral("veth123"), QString(), QStringLiteral("10.0.1.2"), true, true, false, false},
                {QStringLiteral("wlan0"), QStringLiteral("Wi-Fi"), QStringLiteral("Intel Wi-Fi 6E"), QStringLiteral("192.168.1.40"), true, true, false, false},
                {QStringLiteral("{WSL-GUID}"), QStringLiteral("vEthernet (WSL (Hyper-V firewall))"), QStringLiteral("Hyper-V Virtual Ethernet Adapter"), QStringLiteral("172.25.16.1"), true, true, false, false},
                {QStringLiteral("{TEREDO-GUID}"), QStringLiteral("Teredo Tunneling Pseudo-Interface"), QStringLiteral("Microsoft Teredo Tunneling Adapter"), QStringLiteral("203.0.113.99"), true, true, true, false},
            };
            QVERIFY(!StatsBarWidget::selectActiveVpn(excludedOnly).isActive());

            QList<Cand> withWinWg = excludedOnly;
            withWinWg.append({QStringLiteral("{WG-GUID}"), QStringLiteral("Wireguard-Andrew"), QStringLiteral("WireGuard Tunnel"), QStringLiteral("192.168.2.3"), true, true, true, false});
            const Info wgPicked = StatsBarWidget::selectActiveVpn(withWinWg);
            QCOMPARE(wgPicked.interfaceName, QStringLiteral("Wireguard-Andrew"));
            QCOMPARE(wgPicked.ipv4, QStringLiteral("192.168.2.3"));

            QList<Cand> withOvpn = excludedOnly;
            withOvpn.append({QStringLiteral("{OVPN-GUID}"), QStringLiteral("Corp OpenVPN"), QStringLiteral("OpenVPN Data Channel Offload"), QStringLiteral("10.9.0.14"), true, true, true, false});
            const Info ovpnPicked = StatsBarWidget::selectActiveVpn(withOvpn);
            QCOMPARE(ovpnPicked.interfaceName, QStringLiteral("Corp OpenVPN"));
            QCOMPARE(ovpnPicked.ipv4, QStringLiteral("10.9.0.14"));

            QList<Cand> withTailscale = excludedOnly;
            withTailscale.append({QStringLiteral("{TS-GUID}"), QStringLiteral("Tailscale"), QStringLiteral("Tailscale Tunnel"), QStringLiteral("100.88.1.9"), true, true, true, false});
            const Info tsPicked = StatsBarWidget::selectActiveVpn(withTailscale);
            QCOMPARE(tsPicked.interfaceName, QStringLiteral("Tailscale"));
            QCOMPARE(tsPicked.ipv4, QStringLiteral("100.88.1.9"));
        }

        // 6. Deterministic tie-breaking: isRunning preferred, then home-lan, then lexical order
        {
            const QList<Cand> runningTie = {
                {QStringLiteral("wg-alpha"), QStringLiteral("wg-alpha"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.1"), true, false, true, false},
                {QStringLiteral("wg-zeta"), QStringLiteral("wg-zeta"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.2"), true, true, true, false},
            };
            QCOMPARE(StatsBarWidget::selectActiveVpn(runningTie).interfaceName, QStringLiteral("wg-zeta"));

            const QList<Cand> homeLanTie = {
                {QStringLiteral("wg-alpha"), QStringLiteral("wg-alpha"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.1"), true, true, true, false},
                {QStringLiteral("home-lan"), QStringLiteral("home-lan"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.9"), true, true, true, false},
            };
            QCOMPARE(StatsBarWidget::selectActiveVpn(homeLanTie).interfaceName, QStringLiteral("home-lan"));

            const QList<Cand> lexicalTie = {
                {QStringLiteral("wg-beta"), QStringLiteral("wg-beta"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.2"), true, true, true, false},
                {QStringLiteral("wg-alpha"), QStringLiteral("wg-alpha"), QStringLiteral("wireguard"), QStringLiteral("10.1.0.1"), true, true, true, false},
            };
            QCOMPARE(StatsBarWidget::selectActiveVpn(lexicalTie).interfaceName, QStringLiteral("wg-alpha"));
        }
    }

    [[maybe_unused]] static void testStatsBarFullWidthEvenGrowthAndShrink() {
        StatsBarWidget bar;
        bar.resize(1220, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        bar.setGpusForTesting({
            {QStringLiteral("gpu/gpu0"), QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU"), {}, true},
            {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 5080"), {}, true},
        });
        QVERIFY(bar.layout() != nullptr);
        const int itemCount = bar.layout()->count();
        QCOMPARE(itemCount, 7);

        std::vector<int> hintWidths(static_cast<size_t>(itemCount), 0);
        int sumHints = 0;
        for (int i = 0; i < itemCount; ++i) {
            QLayoutItem *li = bar.layout()->itemAt(i);
            QVERIFY(li != nullptr);
            QVERIFY(li->widget() != nullptr);
            hintWidths[static_cast<size_t>(i)] = li->sizeHint().width();
            QVERIFY(hintWidths[static_cast<size_t>(i)] > 0);
            sumHints += hintWidths[static_cast<size_t>(i)];
        }
        QCOMPARE(bar.layout()->itemAt(itemCount - 1)->widget()->objectName(), QStringLiteral("ClockPill"));

        auto snapshotWidths = [&](int targetW) -> std::vector<int> {
            bar.resize(targetW, 74);
            bar.layout()->invalidate();
            bar.layout()->activate();
            QApplication::processEvents();
            std::vector<int> widths(static_cast<size_t>(itemCount), 0);
            if (bar.width() != targetW) {
                QTest::qFail(qPrintable(QStringLiteral("bar width %1 != target %2").arg(bar.width()).arg(targetW)),
                             __FILE__, __LINE__);
                return widths;
            }
            if (bar.layout()->count() != itemCount) {
                QTest::qFail("unexpected layout item count", __FILE__, __LINE__);
                return widths;
            }
            std::vector<QWidget *> cur(static_cast<size_t>(itemCount), nullptr);
            for (int i = 0; i < itemCount; ++i) {
                QWidget *w = bar.layout()->itemAt(i)->widget();
                if (!w || w->height() != 64 || w->width() <= 0) {
                    QTest::qFail("invalid item geometry", __FILE__, __LINE__);
                    return widths;
                }
                cur[static_cast<size_t>(i)] = w;
                widths[static_cast<size_t>(i)] = w->width();
            }
            if (cur.front()->x() != 10) {
                QTest::qFail(qPrintable(QStringLiteral("left margin x=%1").arg(cur.front()->x())), __FILE__, __LINE__);
            }
            if (cur.back()->x() + cur.back()->width() != targetW - 10) {
                QTest::qFail(qPrintable(QStringLiteral("right edge=%1 expected=%2")
                                            .arg(cur.back()->x() + cur.back()->width())
                                            .arg(targetW - 10)),
                             __FILE__, __LINE__);
            }
            for (int i = 0; i < itemCount - 1; ++i) {
                const auto nextIdx = static_cast<size_t>(i) + 1;
                const int gap = cur[nextIdx]->x() -
                                (cur[static_cast<size_t>(i)]->x() + cur[static_cast<size_t>(i)]->width());
                if (gap != 8) {
                    QTest::qFail(qPrintable(QStringLiteral("gap[%1]=%2").arg(i).arg(gap)), __FILE__, __LINE__);
                }
            }
            return widths;
        };

        for (const int w : {360, 600, 900, 1220, 1600, 2200}) {
            const auto widths = snapshotWidths(w);
            QVERIFY(widths[0] > 0);
        }

        const int growBaseW = 20 + 8 * (itemCount - 1) + sumHints + 17;
        const auto wGrowBase = snapshotWidths(growBaseW);
        const auto wGrown = snapshotWidths(growBaseW + itemCount * 100);
        std::vector<int> delta1600;
        std::vector<int> delta2200;
        const auto w1600 = snapshotWidths(1600);
        const auto w2200 = snapshotWidths(2200);
        for (int i = 0; i < itemCount; ++i) {
            const auto idx = static_cast<size_t>(i);
            QCOMPARE(wGrown[idx] - wGrowBase[idx], 100);
            delta1600.push_back(w1600[idx] - hintWidths[idx]);
            delta2200.push_back(w2200[idx] - hintWidths[idx]);
            QVERIFY(delta2200.back() > 0);
        }
        QVERIFY(*std::ranges::max_element(delta1600) -
                    *std::ranges::min_element(delta1600) <= 1);
        QVERIFY(*std::ranges::max_element(delta2200) -
                    *std::ranges::min_element(delta2200) <= 1);

        const int shrinkTargetW = 20 + 8 * (itemCount - 1) + sumHints - itemCount * 40;
        const auto wShrink = snapshotWidths(shrinkTargetW);
        for (int i = 0; i < itemCount; ++i) {
            const auto idx = static_cast<size_t>(i);
            QCOMPARE(wShrink[idx] - hintWidths[idx], -40);
        }

        auto assertUnclampedEven = [&](const std::vector<int> &widths) {
            bool hasUnclamped = false;
            int minDelta = 0;
            int maxDelta = 0;
            for (int i = 0; i < itemCount; ++i) {
                const auto idx = static_cast<size_t>(i);
                QVERIFY(widths[idx] >= 72);
                if (widths[idx] > 72) {
                    const int d = widths[idx] - hintWidths[idx];
                    if (!hasUnclamped) {
                        minDelta = maxDelta = d;
                        hasUnclamped = true;
                    } else {
                        minDelta = std::min(minDelta, d);
                        maxDelta = std::max(maxDelta, d);
                    }
                }
            }
            QVERIFY(hasUnclamped);
            QVERIFY(maxDelta - minDelta <= 1);
        };

        const auto w900 = snapshotWidths(900);
        const auto w1220 = snapshotWidths(1220);
        assertUnclampedEven(w900);
        assertUnclampedEven(w1220);

        bar.setPublicIpForTesting(QStringLiteral("203.0.113.42"));
        for (const int w : {900, 1220, 2000}) {
            bar.resize(w, 74);
            bar.layout()->invalidate();
            bar.layout()->activate();
            QApplication::processEvents();
            const QImage img = bar.grab().toImage();
            QVERIFY(!img.isNull());
            QCOMPARE(img.width(), qRound(w * img.devicePixelRatio()));
            QCOMPARE(img.height(), qRound(74 * img.devicePixelRatio()));
        }

        QApplication::clipboard()->setText(QStringLiteral("stale"));
        QTest::mouseClick(bar.layout()->itemAt(2 + bar.gpuCardCount())->widget(),
                          Qt::LeftButton, Qt::NoModifier, QPoint(20, 24));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("203.0.113.42"));

        MainWindow win;
        win.resize(1100, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *winBar = win.findChild<StatsBarWidget *>();
        QVERIFY(winBar != nullptr);
        QCOMPARE(winBar->width(), win.width());
        QVERIFY(winBar->layout() != nullptr);
        const int winCount = winBar->layout()->count();
        QCOMPARE(winCount, 5 + winBar->gpuCardCount());
        winBar->layout()->invalidate();
        winBar->layout()->activate();
        QApplication::processEvents();

        std::vector<int> winW1100(static_cast<size_t>(winCount), 0);
        for (int i = 0; i < winCount; ++i) {
            winW1100[static_cast<size_t>(i)] = winBar->layout()->itemAt(i)->widget()->width();
        }

        const int grownWinW = 1100 + winCount * 100;
        win.resize(grownWinW, 700);
        QTRY_COMPARE(winBar->width(), grownWinW);
        winBar->layout()->invalidate();
        winBar->layout()->activate();
        QApplication::processEvents();

        for (int i = 0; i < winCount; ++i) {
            const int grown = winBar->layout()->itemAt(i)->widget()->width() - winW1100[static_cast<size_t>(i)];
            QVERIFY(std::abs(grown - 100) <= 1);
        }
    }

    [[maybe_unused]] static void testStatsBarMultiGpuEnumerationAndHotplug() {
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU")),
                 QStringLiteral("5070Ti"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 5080")),
                 QStringLiteral("5080"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("NVIDIA GeForce RTX 4090 SUPER")),
                 QStringLiteral("4090S"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("AMD Radeon RX 7900 XTX")),
                 QStringLiteral("7900XTX"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("Intel(R) Arc(TM) A770 Graphics")),
                 QStringLiteral("A770"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QStringLiteral("Granite Ridge [Radeon 610M]")),
                 QStringLiteral("610M"));
        QCOMPARE(StatsBarWidget::formatGpuShortTag(QString(), 2), QStringLiteral("GPU2"));

        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU")));
        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("NVIDIA GeForce RTX 5080")));
        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("AMD Radeon RX 7900 XTX")));
        QVERIFY(!StatsBarWidget::isIntegratedGpuName(QStringLiteral("Intel(R) Arc(TM) A770 Graphics")));
        QVERIFY(StatsBarWidget::isIntegratedGpuName(QStringLiteral("Granite Ridge [Radeon 610M]")));
        QVERIFY(StatsBarWidget::isIntegratedGpuName(QStringLiteral("AMD Radeon 780M Graphics")));
        QVERIFY(StatsBarWidget::isIntegratedGpuName(QStringLiteral("Intel(R) UHD Graphics")));

        QTemporaryDir tmpProc;
        QVERIFY(tmpProc.isValid());
        auto writeProcGpu = [&](const QString &busId, const QString &modelName) {
            const QString busDir = tmpProc.filePath(busId);
            QVERIFY(QDir().mkpath(busDir));
            QFile f(busDir + QStringLiteral("/information"));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(QStringLiteral("Model: \t\t %1\nIRQ: \t\t 100\n").arg(modelName).toUtf8());
        };
#ifdef Q_OS_WIN
        const QString bus1 = QStringLiteral("0000_01_00.0");
        const QString bus2 = QStringLiteral("0000_09_00.0");
#else
        const QString bus1 = QStringLiteral("0000:01:00.0");
        const QString bus2 = QStringLiteral("0000:09:00.0");
#endif
        writeProcGpu(bus1, QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU"));

        const QList<StatsBarWidget::GpuDescriptor> mixedCandidates{
            {QStringLiteral("gpu/gpu0"), QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU"), {}, true},
            {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 5080"), {}, true},
            {QStringLiteral("gpu/gpu2"), QStringLiteral("Granite Ridge [Radeon 610M]"), {}, false},
        };

        // Unplugged RTX 5080 and integrated Radeon 610M are both filtered out
        const QStringList procSingle = StatsBarWidget::readConnectedNvidiaModelsFromProc(tmpProc.path());
        QCOMPARE(procSingle, QStringList{QStringLiteral("NVIDIA GeForce RTX 5070 Ti Laptop GPU")});
        const auto activeSingle = StatsBarWidget::selectActiveGpus(mixedCandidates, procSingle, true);
        QCOMPARE(activeSingle.size(), 1);
        QCOMPARE(activeSingle[0].tag, QStringLiteral("5070Ti"));

        // Docked RTX 5080 appears alongside RTX 5070 Ti while Radeon 610M stays hidden
        writeProcGpu(bus2, QStringLiteral("NVIDIA GeForce RTX 5080"));
        const QStringList procDual = StatsBarWidget::readConnectedNvidiaModelsFromProc(tmpProc.path());
        QCOMPARE(procDual.size(), 2);
        const auto activeDual = StatsBarWidget::selectActiveGpus(mixedCandidates, procDual, true);
        QCOMPARE(activeDual.size(), 2);
        QCOMPARE(activeDual[0].tag, QStringLiteral("5070Ti"));
        QCOMPARE(activeDual[1].tag, QStringLiteral("5080"));

        // iGPU-only fallback & duplicate model disambiguation
        const auto activeIntegratedOnly = StatsBarWidget::selectActiveGpus(
            {{QStringLiteral("gpu/gpu0"), QStringLiteral("Granite Ridge [Radeon 610M]"), {}, false}},
            {}, false);
        QCOMPARE(activeIntegratedOnly.size(), 1);
        QCOMPARE(activeIntegratedOnly[0].tag, QStringLiteral("610M"));

        const auto activeDup = StatsBarWidget::selectActiveGpus(
            {{QStringLiteral("gpu/gpu0"), QStringLiteral("NVIDIA GeForce RTX 5090"), {}, true},
             {QStringLiteral("gpu/gpu1"), QStringLiteral("NVIDIA GeForce RTX 5090"), {}, true}},
            {}, false);
        QCOMPARE(activeDup.size(), 2);
        QCOMPARE(activeDup[0].tag, QStringLiteral("5090#0"));
        QCOMPARE(activeDup[1].tag, QStringLiteral("5090#1"));

        // Live UI reconciliation across 1 -> 2 -> 3 -> 1 GPUs
        StatsBarWidget bar;
        bar.resize(1600, 74);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));

        auto verifyBarCount = [&](int expectedGpus, const QStringList &expectedTags) {
            QCOMPARE(bar.gpuCardCount(), expectedGpus);
            QCOMPARE(bar.gpuTags(), expectedTags);
            QCOMPARE(bar.layout()->count(), 5 + expectedGpus);
            QCOMPARE(bar.summaryTexts().size(), 4 + expectedGpus);
            bar.layout()->invalidate();
            bar.layout()->activate();
            QApplication::processEvents();
            QWidget *last = bar.layout()->itemAt(bar.layout()->count() - 1)->widget();
            QVERIFY(last != nullptr);
            QCOMPARE(last->objectName(), QStringLiteral("ClockPill"));
            QCOMPARE(last->x() + last->width(), bar.width() - 10);
            QVERIFY(!bar.grab().toImage().isNull());
        };

        bar.setGpusForTesting({mixedCandidates[0]});
        verifyBarCount(1, {QStringLiteral("5070Ti")});

        bar.setGpusForTesting({mixedCandidates[0], mixedCandidates[1]});
        verifyBarCount(2, {QStringLiteral("5070Ti"), QStringLiteral("5080")});

        bar.setGpusForTesting({
            mixedCandidates[0],
            mixedCandidates[1],
            {QStringLiteral("gpu/gpu2"), QStringLiteral("AMD Radeon RX 7900 XTX"), {}, true},
        });
        verifyBarCount(3, {QStringLiteral("5070Ti"), QStringLiteral("5080"), QStringLiteral("7900XTX")});

        bar.setGpusForTesting({mixedCandidates[0]});
        verifyBarCount(1, {QStringLiteral("5070Ti")});
    }

    [[maybe_unused]] static void testMainWindowTerminalSplitsAndIo() {
        MainWindow win;
        win.resize(900, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 1);
        QVERIFY(!tabs->tabBar()->autoHide());

        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);
        TerminalWidget *term = pane->activeTerminal();
        QVERIFY(term != nullptr);

        // Verify live shell responds to typed input through libghostty-vt
        QTest::keyClicks(term, QStringLiteral("echo __GHOSTTY_UNION_OK__"));
        QTest::keyClick(term, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(
            term->plainTextSnapshot().contains(QLatin1String("__GHOSTTY_UNION_OK__")),
            kLiveShellTimeoutMs);

        // Verify horizontal split + zoom toggle
        pane->splitActive(Qt::Horizontal);
        QCOMPARE(pane->findChildren<TerminalWidget *>().size(), 2);
        QVERIFY(pane->activeTerminal() != term);

        pane->toggleZoom();
        QVERIFY(!pane->activeTerminal()->isHidden());
        QVERIFY(term->isHidden());

        pane->toggleZoom();
        QVERIFY(!term->isHidden());
    }

    [[maybe_unused]] static void testTabDoesNotStealTerminalFocus() {
        MainWindow win;
        win.resize(900, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);
        TerminalWidget *term = pane->activeTerminal();
        QVERIFY(term != nullptr);
        term->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(term->hasFocus(), 1000);

        QTest::keyClick(term, Qt::Key_Tab);
        QVERIFY(term->hasFocus());
        QTest::keyClick(term, Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(term->hasFocus());
    }

    [[maybe_unused]] static void testP10kPromptSpacingAndGlyphs() {
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(900, 260);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        QVERIFY(cw >= 4);
        QVERIFY(ch >= 8);

        // Construct a representative p10k multiline prompt matching ~/.p10k.zsh (cols 0..41 on row 0)
        const QString vtSeq =
            QStringLiteral("\x1b[38;2;118;131;144m\u256D\u2500"
                           "\x1b[38;2;33;136;255m\u2591\u2592\u2593"
                           "\x1b[48;2;33;136;255;38;2;255;255;255m \uF303 "
                           "\x1b[38;2;33;136;255;48;2;48;54;61m\uE0B0"
                           "\x1b[38;2;230;237;243;48;2;48;54;61m \uF489 ghostty-union "
                           "\x1b[38;2;48;54;61;49m\uE0B0"
                           "\x1b[38;2;118;131;144m\u2500\u2500\u2500\u2500\u2500\u2500"
                           "\x1b[38;2;48;54;61m\uE0B2"
                           "\x1b[48;2;48;54;61;38;2;88;166;255m \U000F10FE "
                           "\x1b[49;38;2;48;54;61m\u2593\u2592\u2591"
                           "\x1b[38;2;118;131;144m\u2500\u256E\r\n"
                           "\x1b[0;38;2;118;131;144m\u2570\u2500\x1b[0m \x1b[38;2;63;185;80m\u276F\x1b[0m ");
        term.feedVtBytes(vtSeq.toUtf8());

        const QString snap = term.plainTextSnapshot();
        QVERIFY(snap.contains(QStringLiteral("ghostty-union")));
        QVERIFY(snap.contains(QStringLiteral("\uF303")));
        QVERIFY(snap.contains(QStringLiteral("\U000F10FE")));
        QVERIFY(snap.contains(QStringLiteral("\u256D\u2500")));
        QVERIFY(snap.contains(QStringLiteral("\u2570\u2500")));

        const QImage img = term.grab().toImage();
        const qreal imgDpr = img.devicePixelRatio();
        QVERIFY(!img.isNull());

        auto colorDist = [](const QColor &a, const QColor &b) {
            return std::abs(a.red() - b.red()) +
                   std::abs(a.green() - b.green()) +
                   std::abs(a.blue() - b.blue());
        };

        auto cellMaxDistFromBg = [&](int col, int row, const QColor &bgCol, int insetX, int insetY) {
            const int xStart = std::max(0, static_cast<int>(std::ceil((pad.x() + col * cw + insetX) * imgDpr)));
            const int xEnd = std::min(img.width(), static_cast<int>(std::floor((pad.x() + (col + 1) * cw - insetX) * imgDpr)));
            const int yStart = std::max(0, static_cast<int>(std::ceil((pad.y() + row * ch + insetY) * imgDpr)));
            const int yEnd = std::min(img.height(), static_cast<int>(std::floor((pad.y() + (row + 1) * ch - insetY) * imgDpr)));
            int maxDist = 0;
            for (int y = yStart; y < yEnd; ++y) {
                for (int x = xStart; x < xEnd; ++x) {
                    maxDist = std::max(maxDist, colorDist(img.pixelColor(x, y), bgCol));
                }
            }
            return maxDist;
        };

        constexpr QColor seg1Bg(0x21, 0x88, 0xff);
        constexpr QColor seg2Bg(0x30, 0x36, 0x3d);

        // Icon cells (col 6 = U+F303, col 10 = U+F489, col 35 = U+F10FE) must render visible fg ink
        QVERIFY2(cellMaxDistFromBg(6, 0, seg1Bg, 0, 0) > 80, "U+F303 icon did not render visible ink");
        QVERIFY2(cellMaxDistFromBg(10, 0, seg2Bg, 0, 0) > 80, "U+F489 icon did not render visible ink");
        QVERIFY2(cellMaxDistFromBg(35, 0, seg2Bg, 0, 0) > 40, "U+F10FE Supplementary PUA-A icon did not render visible ink");

        // Adjacent right space cells (col 7, col 11, col 36) must stay pure segment background (zero overflow)
        QVERIFY2(cellMaxDistFromBg(7, 0, seg1Bg, 1, 1) <= 4, "U+F303 overflowed into right space padding cell");
        QVERIFY2(cellMaxDistFromBg(11, 0, seg2Bg, 1, 1) <= 4, "U+F489 overflowed into right space padding cell");
        QVERIFY2(cellMaxDistFromBg(36, 0, seg2Bg, 1, 1) <= 4, "U+F10FE overflowed into right space padding cell");

        // Horizontal box-drawing filler dashes (cols 28..30, U+2500) must connect with zero gaps
        constexpr QColor gapLineCol(118, 131, 144);
        const int gx0 = static_cast<int>(std::round((pad.x() + 28 * cw) * imgDpr));
        const int gx1 = static_cast<int>(std::round((pad.x() + 31 * cw) * imgDpr));
        const int gy0 = static_cast<int>(std::floor(pad.y() * imgDpr));
        const int gy1 = static_cast<int>(std::ceil((pad.y() + ch) * imgDpr));
        for (int x = gx0; x < gx1; ++x) {
            bool hasLinePx = false;
            for (int y = gy0; y < gy1; ++y) {
                if (colorDist(img.pixelColor(x, y), gapLineCol) <= 20) {
                    hasLinePx = true;
                    break;
                }
            }
            QVERIFY2(hasLinePx, qPrintable(QStringLiteral("Horizontal gap discontinuity at x=%1").arg(x)));
        }

        // Powerline E0B0 left edge (col 8) and E0B2 right edge (col 33) must be flush top-to-bottom
        const int plRightX = static_cast<int>(std::round((pad.x() + 8 * cw) * imgDpr));
        const int plLeftEdgeX = static_cast<int>(std::round((pad.x() + 34 * cw) * imgDpr)) - 1;
        const int pyMin = static_cast<int>(std::ceil((pad.y() + 2) * imgDpr));
        const int pyMax = static_cast<int>(std::floor((pad.y() + ch - 2) * imgDpr));
        for (int y = pyMin; y < pyMax; ++y) {
            QVERIFY2(colorDist(img.pixelColor(plRightX, y), seg1Bg) <= 12,
                     qPrintable(QStringLiteral("Powerline E0B0 left seam at y=%1").arg(y)));
            QVERIFY2(colorDist(img.pixelColor(plLeftEdgeX, y), seg2Bg) <= 12,
                     qPrintable(QStringLiteral("Powerline E0B2 right seam at y=%1").arg(y)));
        }

        // Shade block ▓ (col 37, U+2593) must fill full row height without vertical step against col 36
        const QColor termBg = img.pixelColor(0, 0);
        const double midCellX = static_cast<double>(pad.x() + 37 * cw) + static_cast<double>(cw) * 0.5;
        const int shadeMidX = static_cast<int>(std::round(midCellX * imgDpr));
        const int topRowY = static_cast<int>(std::floor(pad.y() * imgDpr));
        const int botRowY = static_cast<int>(std::ceil((pad.y() + ch) * imgDpr)) - 1;
        QVERIFY2(colorDist(img.pixelColor(shadeMidX, topRowY), termBg) > 8, "Shade U+2593 stepped down from row top");
        QVERIFY2(colorDist(img.pixelColor(shadeMidX, botRowY), termBg) > 8, "Shade U+2593 clipped above row bottom");
    }

    [[maybe_unused]] static void testTerminalScrollbarMouseDragAndClick() {
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(640, 240);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QVERIFY(term.scrollbarState().total <= term.scrollbarState().len);

        QByteArray lines;
        for (int i = 0; i < 200; ++i) {
            lines.append(QStringLiteral("Line %1\r\n").arg(i, 3, 10, QLatin1Char('0')).toUtf8());
        }
        term.feedVtBytes(lines);

        const auto sbInit = term.scrollbarState();
        QVERIFY(sbInit.total > sbInit.len);
        const uint64_t maxOffset = sbInit.total - sbInit.len;
        QCOMPARE(sbInit.offset, maxOffset);
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("Line 199")));

        // Track click near top jumps viewport to the top of scrollback
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, QPoint(term.width() - 6, 8));
        QCOMPARE(term.scrollbarState().offset, uint64_t{0});
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("Line 000")));

        // Drag thumb smoothly from top -> middle -> bottom (including horizontal drift outside gutter)
        const QPoint pressPt(term.width() - 6, 10);
        QTest::mousePress(&term, Qt::LeftButton, Qt::NoModifier, pressPt);

        const QPointF midLocal(static_cast<qreal>(term.width() - 6), static_cast<qreal>(term.height()) * 0.5);
        QMouseEvent midMove(QEvent::MouseMove, midLocal,
                            term.mapToGlobal(midLocal.toPoint()),
                            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &midMove);
        const uint64_t midOffset = term.scrollbarState().offset;
        QVERIFY(midOffset > 0);
        QVERIFY(midOffset < maxOffset);

        const QPointF botLocal(static_cast<qreal>(term.width() - 100), static_cast<qreal>(term.height() - 4));
        QMouseEvent botMove(QEvent::MouseMove, botLocal,
                            term.mapToGlobal(botLocal.toPoint()),
                            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &botMove);
        QCOMPARE(term.scrollbarState().offset, maxOffset);
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("Line 199")));

        QTest::mouseRelease(&term, Qt::LeftButton, Qt::NoModifier, botLocal.toPoint());
        QVERIFY(!term.grab().toImage().isNull());

        // Scrollbar gutter keeps priority over PTY mouse tracking modes
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1000h\x1b[?1006h"));
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, QPoint(term.width() - 6, 8));
        QCOMPARE(term.scrollbarState().offset, uint64_t{0});
    }

    [[maybe_unused]] static void testOsc7AndKittyPwdTracking() {
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://arch_laptop/home/ak/projects%20dir"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/home/ak/projects dir"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("kitty-shell-cwd://arch_laptop/home/ak/100%20literal"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/home/ak/100%20literal"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file:///tmp"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/tmp"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("/var/tmp"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/var/tmp"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://prod_box/etc/hosts"),
                     QStringLiteral("arch_laptop")),
                 QString());
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://winbox/C:/Users/demo/proj"),
                     QStringLiteral("winbox")),
                 QStringLiteral("C:/Users/demo/proj"));

        TerminalWidget term(QStringLiteral("/"), nullptr, /*startShell=*/false);
        const QString host = QSysInfo::machineHostName();
        QVERIFY(!host.isEmpty());

        term.feedVtBytes(QStringLiteral("\x1b]7;file://%1/tmp\x1b\\").arg(host).toUtf8());
        QCOMPARE(term.currentWorkingDirectory(), QStringLiteral("/tmp"));

        term.feedVtBytes(QStringLiteral("\x1b]7;kitty-shell-cwd://%1/var/tmp\x07").arg(host).toUtf8());
        QCOMPARE(term.currentWorkingDirectory(), QStringLiteral("/var/tmp"));

        term.feedVtBytes(QByteArrayLiteral("\x1b]7;file://untrusted_remote_host/etc\x07"));
        QCOMPARE(term.currentWorkingDirectory(), QStringLiteral("/var/tmp"));
    }

    [[maybe_unused]] static void testCtrlHoverAndCtrlClickLinksAndFiles() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QVERIFY(QDir().mkpath(tmpDir.filePath(QStringLiteral("src"))));
        {
            QFile f1(tmpDir.filePath(QStringLiteral("CMakeLists.txt")));
            QVERIFY(f1.open(QIODevice::WriteOnly));
            f1.write("cmake_minimum_required(VERSION 3.24)\n");
        }
        {
            QFile f2(tmpDir.filePath(QStringLiteral("src/Widget.cpp")));
            QVERIFY(f2.open(QIODevice::WriteOnly));
            f2.write("int widget() { return 0; }\n");
        }

        const QString canonicalRoot = QFileInfo(tmpDir.path()).canonicalFilePath();
        TerminalWidget term(canonicalRoot, nullptr, /*startShell=*/false);
        term.resize(760, 360);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        const int cols = std::max(20, (term.width() - 6 - 12) / cw);
        auto cellCenter = [&](int col, int row) {
            return QPoint(pad.x() + col * cw + cw / 2, pad.y() + row * ch + ch / 2);
        };

        const QString host = QSysInfo::machineHostName();
        const QString canonicalWidget = QFileInfo(tmpDir.filePath(QStringLiteral("src/Widget.cpp"))).canonicalFilePath();
        const QString canonicalCmake = QFileInfo(tmpDir.filePath(QStringLiteral("CMakeLists.txt"))).canonicalFilePath();

        // Row 0: OSC 8 link
        // Row 1..2: soft-wrapped https:// URL
        // Row 3: src/Widget.cpp:128:9: error:
        // Row 4: ./CMakeLists.txt:15
        // Row 5: CMakeLists.txt
        // Row 6: origin/develop (non-existent, must not match)
        const int wrapSlugLen = std::max(20, cols - 10);
        const QString longUrl = QStringLiteral("https://example.com/") + QString(wrapSlugLen, QLatin1Char('a'));
        auto toFileUriPath = [](const QString &p) -> QString {
            return p.startsWith(QLatin1Char('/')) ? p : (QLatin1Char('/') + p);
        };
        QByteArray vt;
        vt.append(QStringLiteral("\x1b]7;file://%1%2\x1b\\").arg(host, toFileUriPath(canonicalRoot)).toUtf8());
        vt.append(QStringLiteral("\x1b]8;;file://%1%2#L42\x1b\\Widget\x1b]8;;\x1b\\\r\n")
                      .arg(host, toFileUriPath(canonicalWidget)).toUtf8());
        vt.append(longUrl.toUtf8());
        vt.append("\r\n");
        vt.append("src/Widget.cpp:128:9: error:\r\n");
        vt.append("./CMakeLists.txt:15\r\n");
        vt.append("CMakeLists.txt\r\n");
        vt.append("origin/develop\r\n");
        term.feedVtBytes(vt);

        QList<GhosttyUnionLink::ResolvedLink> openedLinks;
        term.setLinkOpenHandlerForTesting([&](const GhosttyUnionLink::ResolvedLink &lnk) {
            openedLinks.push_back(lnk);
            return true;
        });

        QByteArray ptyBytes;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) {
            ptyBytes.append(b);
        });

        auto sendMove = [&](const QPoint &pt, Qt::KeyboardModifiers mods) {
            QMouseEvent ev(QEvent::MouseMove, QPointF(pt), QPointF(term.mapToGlobal(pt)),
                           Qt::NoButton, Qt::NoButton, mods);
            QCoreApplication::sendEvent(&term, &ev);
        };

        // 1. Hover OSC 8 on row 0
        sendMove(cellCenter(2, 0), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QVERIFY(term.hoveredLink().isOsc8);
        QVERIFY(term.hoveredLink().isLocalFile);
        QCOMPARE(term.hoveredLink().target, canonicalWidget);
        QCOMPARE(term.hoveredLink().line, 42);
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);

        // 2. Hover soft-wrapped URL on row 2 (continuation of row 1)
        sendMove(cellCenter(4, 2), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QVERIFY(!term.hoveredLink().isLocalFile);
        QCOMPARE(term.hoveredLink().target, longUrl);
        QCOMPARE(term.hoveredLink().spans.size(), 2);

        // 3. Hover src/Widget.cpp:128:9 on row 3 -> line 128, col 9
        sendMove(cellCenter(4, 3), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QCOMPARE(term.hoveredLink().target, canonicalWidget);
        QCOMPARE(term.hoveredLink().line, 128);
        QCOMPARE(term.hoveredLink().column, 9);
        QVERIFY(!term.grab().toImage().isNull());

        // 4. Stationary Ctrl press & release updates hover state
        sendMove(cellCenter(4, 4), Qt::NoModifier);
        QVERIFY(!term.hoveredLink().isValid());
        QCOMPARE(term.cursor().shape(), Qt::IBeamCursor);

        QKeyEvent ctrlPress(QEvent::KeyPress, Qt::Key_Control, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &ctrlPress);
        QVERIFY(term.hoveredLink().isValid());
        QCOMPARE(term.hoveredLink().target, canonicalCmake);
        QCOMPARE(term.hoveredLink().line, 15);
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);

        QKeyEvent ctrlRelease(QEvent::KeyRelease, Qt::Key_Control, Qt::ControlModifier);
        QCoreApplication::sendEvent(&term, &ctrlRelease);
        QVERIFY(!term.hoveredLink().isValid());
        QCOMPARE(term.cursor().shape(), Qt::IBeamCursor);

        // 5. Bare CMakeLists.txt on row 5 resolves in cwd
        sendMove(cellCenter(3, 5), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QCOMPARE(term.hoveredLink().target, canonicalCmake);

        // 6. Non-existent origin/develop on row 6 must NOT match
        sendMove(cellCenter(3, 6), Qt::ControlModifier);
        QVERIFY(!term.hoveredLink().isValid());

        // 7. Ctrl+Click opens src/Widget.cpp:128:9 (normal mode)
        openedLinks.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, cellCenter(4, 3));
        QCOMPARE(openedLinks.size(), 1);
        QCOMPARE(openedLinks.back().target, canonicalWidget);
        QCOMPARE(openedLinks.back().line, 128);
        QCOMPARE(openedLinks.back().column, 9);

        // 8. Under mouse tracking (?1000h + ?1006h), Ctrl+Click on link still opens link without leaking to PTY,
        //    whereas Ctrl+Click on non-link cell forwards SGR mouse sequence to PTY.
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1000h\x1b[?1006h"));
        ptyBytes.clear();
        openedLinks.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, cellCenter(4, 3));
        QCOMPARE(openedLinks.size(), 1);
        QVERIFY(ptyBytes.isEmpty());

        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, cellCenter(3, 6));
        QCOMPARE(openedLinks.size(), 1);
        QVERIFY(ptyBytes.contains("\x1b[<"));
    }

    [[maybe_unused]] static void testGhosttySurfaceParityFeatures() {
        // 1. Unfocused split dimming (`unfocused-split-opacity = 0.88`)
        TerminalTabPane pane;
        pane.resize(800, 400);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));

        TerminalWidget *t1 = pane.activeTerminal();
        QVERIFY(t1 != nullptr);
        QVERIFY(!t1->isUnfocusedSplitDimmed());

        pane.splitActive(Qt::Horizontal);
        TerminalWidget *t2 = pane.activeTerminal();
        QVERIFY(t2 != nullptr && t2 != t1);
        QVERIFY(t1->isUnfocusedSplitDimmed());
        QVERIFY(!t2->isUnfocusedSplitDimmed());

        QTest::mouseClick(t1, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        QVERIFY(!t1->isUnfocusedSplitDimmed());
        QVERIFY(t2->isUnfocusedSplitDimmed());

        pane.toggleZoom();
        QVERIFY(!t1->isUnfocusedSplitDimmed());
        pane.toggleZoom();
        QVERIFY(!t1->isUnfocusedSplitDimmed());
        QVERIFY(t2->isUnfocusedSplitDimmed());

        // 2. DEC mode 1004 focus events, OSC 22 pointer shapes, OSC 133 click-to-move & prompt jump
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(640, 240);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QByteArray ptyBytes;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) {
            ptyBytes.append(b);
        });

        term.feedVtBytes(QByteArrayLiteral("\x1b[?1004h"));
        {
            QFocusEvent fin(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &fin);
            QFocusEvent focusOutEv(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &focusOutEv);
        }
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[I\x1b[O"));

        ptyBytes.clear();
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1004l"));
        {
            QFocusEvent fin(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &fin);
        }
        QVERIFY(ptyBytes.isEmpty());

        // OSC 22 cursor shapes
        term.feedVtBytes(QByteArrayLiteral("\x1b]22;pointer\x07"));
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);
        term.feedVtBytes(QByteArrayLiteral("\x1b]22;text\x07"));
        QCOMPARE(term.cursor().shape(), Qt::IBeamCursor);

        // OSC 133 click-to-move
        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        auto cellCenter = [&](int col, int row) {
            return QPoint(pad.x() + col * cw + cw / 2, pad.y() + row * ch + ch / 2);
        };

        term.feedVtBytes(QByteArrayLiteral("\x1b]133;A\x07$ \x1b]133;B\x07" "hello!"));
        ptyBytes.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, cellCenter(3, 0));
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D"));

        // Clicking prompt cells or alt-screen must not send arrow keys
        ptyBytes.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, cellCenter(0, 0));
        QVERIFY(ptyBytes.isEmpty());

        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049h\x1b]133;A\x07$ \x1b]133;B\x07" "hello!"));
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, cellCenter(3, 0));
        QVERIFY(ptyBytes.isEmpty());
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049l"));

        // Prompt jump (Ctrl+Shift+Up)
        QByteArray promptLines = QByteArrayLiteral("\r\n\x1b]133;A\x07prompt1\r\n\x1b]133;C\x07");
        for (int i = 0; i < 60; ++i) {
            promptLines.append(QStringLiteral("output %1\r\n").arg(i).toUtf8());
        }
        promptLines.append("\x1b]133;A\x07prompt2 ");
        term.feedVtBytes(promptLines);
        const auto sbBefore = term.scrollbarState();
        QVERIFY(sbBefore.total > sbBefore.len);
        const uint64_t maxOffset = sbBefore.total - sbBefore.len;
        QCOMPARE(sbBefore.offset, maxOffset);
        // Prompt jump (Ctrl+Shift+Up on Linux, Ctrl+Shift+PageUp on Windows, Cmd+Up on macOS)
#if defined(Q_OS_WIN)
        QTest::keyClick(&term, Qt::Key_PageUp, Qt::ControlModifier | Qt::ShiftModifier);
#elif defined(Q_OS_MACOS)
        QTest::keyClick(&term, Qt::Key_Up, Qt::ControlModifier);
#else
        QTest::keyClick(&term, Qt::Key_Up, Qt::ControlModifier | Qt::ShiftModifier);
#endif
        QVERIFY(term.scrollbarState().offset < maxOffset);

        // Shell quoting for drag-and-drop paths
        QCOMPARE(GhosttyUnionLink::shellQuotePaths({QUrl::fromLocalFile(QStringLiteral("/tmp/a b/c'd.txt"))}),
                 QStringLiteral("'/tmp/a b/c'\\''d.txt'"));

#ifndef Q_OS_WIN
        // Live shell integration check: cd updates liveWorkingDirectory() via OSC 7 or /proc/<pid>/cwd
        QTemporaryDir cdTarget;
        QVERIFY(cdTarget.isValid());
        const QString canonicalTarget = QFileInfo(cdTarget.path()).canonicalFilePath();

        MainWindow win;
        win.resize(900, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *mainPane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(mainPane != nullptr);
        TerminalWidget *liveTerm = mainPane->activeTerminal();
        QVERIFY(liveTerm != nullptr);

        QTest::keyClicks(liveTerm, QStringLiteral("cd %1 && echo __ZSH_CD_DONE__")
                                       .arg(GhosttyUnionLink::shellQuoteSingle(cdTarget.path())));
        QTest::keyClick(liveTerm, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(
            liveTerm->plainTextSnapshot().contains(QLatin1String("__ZSH_CD_DONE__")),
            kLiveShellTimeoutMs);
        QTRY_COMPARE_WITH_TIMEOUT(liveTerm->liveWorkingDirectory(), canonicalTarget, kLiveShellTimeoutMs);
#endif
    }

    [[maybe_unused]] static void testCtrlDFocusShiftAcrossNestedSplitsAndTabs() {
        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->focusPolicy(), Qt::NoFocus);
        QCOMPARE(tabs->tabBar()->focusPolicy(), Qt::NoFocus);

        auto waitShellReady = [](TerminalWidget *t, const QString &id) {
            const QString expected = QStringLiteral("__RDY_%1__").arg(id);
#ifdef Q_OS_WIN
            QTest::keyClicks(t, QStringLiteral("echo __RDY_^%1__").arg(id));
#else
            QTest::keyClicks(t, QStringLiteral("printf '%s%s\\n' __RDY_ %1__").arg(id));
#endif
            QTest::keyClick(t, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(t->plainTextSnapshot().contains(expected), kLiveShellTimeoutMs);
            QTest::qWait(80);
        };

        auto closeShellPane = [](TerminalWidget *t) {
#ifdef Q_OS_WIN
            QTest::keyClicks(t, QStringLiteral("exit"));
            QTest::keyClick(t, Qt::Key_Return);
#else
            QTest::keyClick(t, Qt::Key_D, kPhysicalCtrlMod);
#endif
        };

        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);
        TerminalWidget *tA = pane->activeTerminal();
        QVERIFY(tA != nullptr);
        waitShellReady(tA, QStringLiteral("A"));

        pane->splitActive(Qt::Horizontal);
        TerminalWidget *tB = pane->activeTerminal();
        QVERIFY(tB != nullptr && tB != tA);
        waitShellReady(tB, QStringLiteral("B"));

        pane->splitActive(Qt::Vertical);
        TerminalWidget *tC = pane->activeTerminal();
        QVERIFY(tC != nullptr && tC != tB && tC != tA);
        QTRY_VERIFY_WITH_TIMEOUT(tC->hasFocus(), 2000);
        waitShellReady(tC, QStringLiteral("C"));

        // Ctrl+D (or `exit` on Windows) on C (layout A | (B / C)) must collapse nested splitter and return focus to MRU B
        const QPointer<TerminalWidget> guardA(tA);
        const QPointer<TerminalWidget> guardB(tB);
        closeShellPane(tC);
        QTRY_COMPARE_WITH_TIMEOUT(pane->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
        QVERIFY(guardB);
        QCOMPARE(pane->activeTerminal(), guardB.data());
        QTRY_VERIFY_WITH_TIMEOUT(guardB && guardB->hasFocus(), 2000);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(guardB.data()));

        // Typing into QApplication::focusWidget() reaches B directly
        QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("echo __AFTER_CTRL_D_B__"));
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(guardB && guardB->plainTextSnapshot().contains(QLatin1String("__AFTER_CTRL_D_B__")), kLiveShellTimeoutMs);
        QVERIFY(guardB);

        // MRU focus order: split -> click A -> click C2 -> close C2 must return focus to A
        pane->splitActive(Qt::Vertical);
        TerminalWidget *tC2 = pane->activeTerminal();
        QVERIFY(tC2 != nullptr && tC2 != tB && tC2 != tA);
        waitShellReady(tC2, QStringLiteral("C2"));

        QVERIFY(guardA);
        QTest::mouseClick(guardA, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
        QTRY_VERIFY_WITH_TIMEOUT(guardA && guardA->hasFocus(), 2000);
        QTest::mouseClick(tC2, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
        QTRY_VERIFY_WITH_TIMEOUT(tC2->hasFocus(), 2000);

        closeShellPane(tC2);
        QTRY_COMPARE_WITH_TIMEOUT(pane->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
        QVERIFY(guardA);
        QCOMPARE(pane->activeTerminal(), guardA.data());
        QTRY_VERIFY_WITH_TIMEOUT(guardA && guardA->hasFocus(), 2000);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(guardA.data()));

        // MRU tab focus restoration: open 3 tabs, visit Tab 0 -> Tab 2, close Tab 2 -> restores Tab 0
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 3, 3000);

        tabs->setCurrentIndex(0);
        QApplication::processEvents();
        tabs->setCurrentIndex(2);
        QApplication::processEvents();

        auto *pane2 = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane2 != nullptr);
        TerminalWidget *tab2Term = pane2->activeTerminal();
        QVERIFY(tab2Term != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(tab2Term->hasFocus(), 2000);
        waitShellReady(tab2Term, QStringLiteral("TAB2"));

        closeShellPane(tab2Term);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, kLiveShellTimeoutMs);
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(tabs->currentWidget(), static_cast<QWidget *>(pane));
        QTRY_VERIFY_WITH_TIMEOUT(tA->hasFocus(), 2000);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(tA));
    }

    [[maybe_unused]] static void testSplitRearrangementDragSwapDockAndDetach() {
        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);

        TerminalWidget *tA = pane->activeTerminal();
        QVERIFY(tA != nullptr);
        QVERIFY(!tA->isSplitRearrangeable());

        pane->splitActive(Qt::Horizontal);
        TerminalWidget *tB = pane->activeTerminal();
        QVERIFY(tB != nullptr && tB != tA);
        QVERIFY(tA->isSplitRearrangeable());
        QVERIFY(tB->isSplitRearrangeable());
        QApplication::processEvents();
        QVERIFY(tA->mapTo(pane, QPoint(0, 0)).x() < tB->mapTo(pane, QPoint(0, 0)).x());

        auto dragBetweenWidgets = [](TerminalWidget *src,
                                     const QPoint &srcLocalStart,
                                     TerminalWidget *dst,
                                     const QPoint &dstLocalEnd,
                                     Qt::KeyboardModifiers mods) {
            const QPoint gStart = src->mapToGlobal(srcLocalStart);
            const QPoint gEnd = dst->mapToGlobal(dstLocalEnd);
            const QPoint dstInSrc = src->mapFromGlobal(gEnd);
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(srcLocalStart), QPointF(gStart),
                              Qt::LeftButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(src, &press);
            QMouseEvent step(QEvent::MouseMove, QPointF(srcLocalStart + QPoint(10, 10)),
                             QPointF(gStart + QPoint(10, 10)),
                             Qt::NoButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(src, &step);
            QMouseEvent move(QEvent::MouseMove, QPointF(dstInSrc), QPointF(gEnd),
                             Qt::NoButton, Qt::LeftButton, mods);
            QCoreApplication::sendEvent(src, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(dstInSrc), QPointF(gEnd),
                                Qt::LeftButton, Qt::NoButton, mods);
            QCoreApplication::sendEvent(src, &release);
            QApplication::processEvents();
        };

        // 1. Hover-grip drag CenterSwap: drag tB onto center of tA -> tB moves left, tA moves right
        const QPoint gripB = tB->splitGripRect().center().toPoint();
        QCOMPARE(pane->previewDropZoneForTesting(tB, tA->mapToGlobal(tA->rect().center())),
                 TerminalTabPane::DropZone::CenterSwap);
        dragBetweenWidgets(tB, gripB, tA, tA->rect().center(), Qt::NoModifier);
        QVERIFY(tB->mapTo(pane, QPoint(0, 0)).x() < tA->mapTo(pane, QPoint(0, 0)).x());
        QCOMPARE(pane->activeTerminal(), tB);
        QTRY_VERIFY_WITH_TIMEOUT(tB->hasFocus(), 2000);

        // 2. Ctrl+Alt+LeftDrag Bottom edge re-dock: drag tB onto bottom band of tA -> tA above, tB below
        const QPoint botA(tA->width() / 2, tA->height() - 30);
        QCOMPARE(pane->previewDropZoneForTesting(tB, tA->mapToGlobal(botA)),
                 TerminalTabPane::DropZone::Bottom);
        dragBetweenWidgets(tB, tB->rect().center(), tA, botA, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(tB->mapTo(pane, QPoint(0, 0)).y() > tA->mapTo(pane, QPoint(0, 0)).y());
        QTRY_VERIFY_WITH_TIMEOUT(tB->hasFocus(), 2000);

        // 3. 3-pane RootRight full-height dock + keyboard moveSplit / rotate / equalize
        pane->splitActive(Qt::Horizontal);
        TerminalWidget *tC = pane->activeTerminal();
        QVERIFY(tC != nullptr && tC != tB && tC != tA);
        QApplication::processEvents();

        const QPoint rootRightGlobal = pane->mapToGlobal(QPoint(pane->width() - 6, pane->height() / 2));
        QCOMPARE(pane->previewDropZoneForTesting(tC, rootRightGlobal),
                 TerminalTabPane::DropZone::RootRight);
        QVERIFY(pane->dockTerminal(tC, nullptr, TerminalTabPane::DropZone::RootRight));
        QApplication::processEvents();
        QVERIFY(tC->mapTo(pane, QPoint(0, 0)).x() > tA->mapTo(pane, QPoint(0, 0)).x());
        QVERIFY(tC->height() >= pane->height() - 10);

        const int xBeforeMove = tC->mapTo(pane, QPoint(0, 0)).x();
        QVERIFY(pane->moveSplit(-1, 0));
        QApplication::processEvents();
        QVERIFY(tC->mapTo(pane, QPoint(0, 0)).x() < xBeforeMove);

        pane->rotateSplitOrientation();
        pane->equalizeSplits();
        QApplication::processEvents();
        QTRY_VERIFY_WITH_TIMEOUT(tC->hasFocus(), 2000);

        // 4. Dragging split onto tab bar detaches live terminal into a new tab without losing PTY
        QTest::keyClicks(tC, QStringLiteral("echo __BEFORE_DETACH__"));
        QTest::keyClick(tC, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(tC->plainTextSnapshot().contains(QLatin1String("__BEFORE_DETACH__")), kLiveShellTimeoutMs);

        const QPoint tabBarGlobal = pane->mapToGlobal(QPoint(pane->width() / 2, -16));
        QCOMPARE(pane->previewDropZoneForTesting(tC, tabBarGlobal),
                 TerminalTabPane::DropZone::DetachTab);
        const QPoint dstInC = tC->mapFromGlobal(tabBarGlobal);
        const QPoint gripC = tC->splitGripRect().center().toPoint();
        QMouseEvent pressC(QEvent::MouseButtonPress, QPointF(gripC), QPointF(tC->mapToGlobal(gripC)),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &pressC);
        QMouseEvent stepC(QEvent::MouseMove, QPointF(gripC + QPoint(8, 8)),
                          QPointF(tC->mapToGlobal(gripC + QPoint(8, 8))),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &stepC);
        QMouseEvent moveC(QEvent::MouseMove, QPointF(dstInC), QPointF(tabBarGlobal),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &moveC);
        QMouseEvent relC(QEvent::MouseButtonRelease, QPointF(dstInC), QPointF(tabBarGlobal),
                         Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tC, &relC);

        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
        auto *newPane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(newPane != nullptr && newPane != pane);
        QCOMPARE(newPane->activeTerminal(), tC);
        QVERIFY(!tC->isSplitRearrangeable());
        QTRY_VERIFY_WITH_TIMEOUT(tC->hasFocus(), 2000);
        QVERIFY(tC->plainTextSnapshot().contains(QLatin1String("__BEFORE_DETACH__")));
        QCOMPARE(pane->findChildren<TerminalWidget *>().size(), 2);

        // Verify live PTY still responds in detached tab
        QTest::keyClicks(tC, QStringLiteral("echo __AFTER_DETACH__"));
        QTest::keyClick(tC, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(tC->plainTextSnapshot().contains(QLatin1String("__AFTER_DETACH__")), kLiveShellTimeoutMs);
    }

    [[maybe_unused]] static void testTabCloseCustomModalAndMultiTabIsolation() {
        MainWindow win;
        win.resize(960, 620);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *bar = tabs->tabBar();
        QVERIFY(bar != nullptr);

        auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
        auto *card = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmCard"));
        auto *titleLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTitle"));
        auto *targetLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTarget"));
        auto *paneBadge = win.findChild<QLabel *>(QStringLiteral("tabClosePaneBadge"));
        auto *bodyLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalBody"));
        auto *cancelBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseCancelButton"));
        auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
        QVERIFY(modal != nullptr);
        QVERIFY(card != nullptr);
        QVERIFY(titleLbl != nullptr);
        QVERIFY(targetLbl != nullptr);
        QVERIFY(paneBadge != nullptr);
        QVERIFY(bodyLbl != nullptr);
        QVERIFY(cancelBtn != nullptr);
        QVERIFY(confirmBtn != nullptr);
        QVERIFY(!modal->isVisible());

        auto findCloseButtonForTab = [bar](int idx) -> QAbstractButton * {
            if (auto *btn = qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::RightSide))) {
                return btn;
            }
            return qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::LeftSide));
        };

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 != nullptr);
        TerminalWidget *term0 = pane0->activeTerminal();
        QVERIFY(term0 != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // Open a second tab
        QTest::keyClick(term0, Qt::Key_T, kNewTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        QVERIFY(pane1 != nullptr);
        QCOMPARE(pane1->terminalCount(), 1);
        TerminalWidget *term1 = pane1->activeTerminal();
        QVERIFY(term1 != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);
        tabs->setTabText(1, QStringLiteral("work-tab"));
        QApplication::processEvents();

        // 1. Clicking real QTabBar close button opens in-window custom modal (no OS QMessageBox)
        QAbstractButton *closeTab1Btn = findCloseButtonForTab(1);
        QVERIFY(closeTab1Btn != nullptr);
        QTest::mouseClick(closeTab1Btn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QCOMPARE(QApplication::activeModalWidget(), static_cast<QWidget *>(nullptr));
        QCOMPARE(modal->geometry(), win.rect());
        QCOMPARE(titleLbl->text(), QStringLiteral("Close Tab?"));
        QCOMPARE(confirmBtn->text(), QStringLiteral("Close Tab"));
        QVERIFY(targetLbl->text().contains(QLatin1String("work-tab")));
        QVERIFY(!paneBadge->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(cancelBtn->hasFocus(), 2000);

        // Window shortcuts must be blocked while modal is open
        QTest::keyClick(cancelBtn, Qt::Key_T, kNewTabShortcutMods);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);
        QVERIFY(modal->isVisible());

        // Modal tracks window resize and paints cleanly; clicking inside card does NOT dismiss it
        win.resize(1040, 660);
        QTRY_COMPARE_WITH_TIMEOUT(modal->geometry(), win.rect(), 2000);
        QVERIFY(!win.grab().toImage().isNull());
        QTest::mouseClick(titleLbl, Qt::LeftButton);
        QApplication::processEvents();
        QVERIFY(modal->isVisible());

        // Accidental Enter/Return cancels safely (Cancel is focused by default)
        QTest::keyClick(cancelBtn, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QVERIFY(win.isVisible());
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);

        // 2. Escape and clicking backdrop scrim outside the card both cancel safely
        QTest::mouseClick(closeTab1Btn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QTest::keyClick(cancelBtn, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);

        QTest::mouseClick(closeTab1Btn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QTest::mouseClick(modal, Qt::LeftButton, Qt::NoModifier, QPoint(8, 8));
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(term1->hasFocus(), 2000);

        // 3. Multi-split tab: tab close shows pane count; Ctrl+Shift+W closes active split without modal
        pane1->splitActive(Qt::Horizontal);
        QCOMPARE(pane1->terminalCount(), 2);
        QTest::mouseClick(findCloseButtonForTab(1), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QCOMPARE(titleLbl->text(), QStringLiteral("Close Tab with 2 Panes?"));
        QVERIFY(paneBadge->isVisible());
        QCOMPARE(paneBadge->text(), QStringLiteral("2 panes"));
        QVERIFY(bodyLbl->text().contains(QLatin1String("2 split panes")));
        QTest::mouseClick(cancelBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(pane1->terminalCount(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(pane1->activeTerminal() && pane1->activeTerminal()->hasFocus(), 2000);

        QTest::keyClick(pane1->activeTerminal(), Qt::Key_W, kCloseTabShortcutMods);
        QTRY_COMPARE_WITH_TIMEOUT(pane1->terminalCount(), 1, 2000);
        QVERIFY(!modal->isVisible());
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(pane1->activeTerminal() && pane1->activeTerminal()->hasFocus(), 2000);

        // 4. Closing a non-active tab via its close button closes ONLY that tab, keeping active tab & app open
        tabs->setTabText(0, QStringLiteral("main-tab"));
        tabs->setTabText(1, QStringLiteral("build-tab"));
        tabs->setCurrentIndex(0);
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);
        const QPointer<TerminalTabPane> guardPane1(pane1);
        QTest::mouseClick(findCloseButtonForTab(1), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
        QCOMPARE(confirmBtn->text(), QStringLiteral("Close Tab"));
        QVERIFY(targetLbl->text().contains(QLatin1String("build-tab")));
        QVERIFY(!targetLbl->text().contains(QLatin1String("main-tab")));

        // Arrow-key navigation inside modal: Right focuses Close, Left focuses Cancel, Tab toggles
        QTest::keyClick(cancelBtn, Qt::Key_Right);
        QTRY_VERIFY_WITH_TIMEOUT(confirmBtn->hasFocus(), 2000);
        QTest::keyClick(confirmBtn, Qt::Key_Left);
        QTRY_VERIFY_WITH_TIMEOUT(cancelBtn->hasFocus(), 2000);
        QTest::keyClick(cancelBtn, Qt::Key_Tab);
        QTRY_VERIFY_WITH_TIMEOUT(confirmBtn->hasFocus(), 2000);

        // Return while Close is focused confirms closing ONLY Tab 1
        QTest::keyClick(confirmBtn, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
        QVERIFY(win.isVisible());
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), static_cast<QWidget *>(pane0));
        QTRY_VERIFY_WITH_TIMEOUT(guardPane1.isNull(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);
    }

    [[maybe_unused]] static void testClosingLastTabClosesWindowAndHandlesConcurrentExits() {
        auto findCloseButtonForTab = [](QTabBar *bar, int idx) -> QAbstractButton * {
            if (auto *btn = qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::RightSide))) {
                return btn;
            }
            return qobject_cast<QAbstractButton *>(bar->tabButton(idx, QTabBar::LeftSide));
        };

        // 1. Single-tab window: Cancel keeps window & tab open; Close Window exits window
        {
            MainWindow win;
            win.resize(960, 620);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.activateWindow();

            auto *tabs = win.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
            auto *titleLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTitle"));
            auto *cancelBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseCancelButton"));
            auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
            QVERIFY(modal && titleLbl && cancelBtn && confirmBtn);

            QCOMPARE(tabs->count(), 1);
            const QPointer<TerminalTabPane> origPane(qobject_cast<TerminalTabPane *>(tabs->widget(0)));
            QVERIFY(origPane);
            QTRY_VERIFY_WITH_TIMEOUT(origPane->activeTerminal() && origPane->activeTerminal()->hasFocus(), 2000);

            QAbstractButton *closeBtn0 = findCloseButtonForTab(tabs->tabBar(), 0);
            QVERIFY(closeBtn0 != nullptr);
            QTest::mouseClick(closeBtn0, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QCOMPARE(titleLbl->text(), QStringLiteral("Close Window?"));
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Window"));
            QVERIFY(!win.grab().toImage().isNull());

            QTest::mouseClick(cancelBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
            QVERIFY(win.isVisible());
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(tabs->widget(0), static_cast<QWidget *>(origPane.data()));

            QTest::mouseClick(findCloseButtonForTab(tabs->tabBar(), 0), Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QTest::mouseClick(confirmBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!win.isVisible(), 2000);
            QCOMPARE(tabs->count(), 0);
            QTRY_VERIFY_WITH_TIMEOUT(origPane.isNull(), 2000);
        }

        // 2. Single-tab window via Ctrl+Shift+W: confirms and closes the window
        {
            MainWindow win;
            win.resize(960, 620);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.activateWindow();

            auto *tabs = win.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
            auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
            auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
            QVERIFY(modal && confirmBtn && pane0 && pane0->activeTerminal());
            QTRY_VERIFY_WITH_TIMEOUT(pane0->activeTerminal()->hasFocus(), 2000);

            QTest::keyClick(pane0->activeTerminal(), Qt::Key_W, kCloseTabShortcutMods);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Window"));
            QTest::mouseClick(confirmBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!win.isVisible(), 2000);
        }

        // 3. Dynamic last-tab upgrade & auto-dismiss when tabs exit concurrently while modal is open
        {
            MainWindow win;
            win.resize(960, 620);
            win.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win));
            win.activateWindow();

            auto *tabs = win.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            auto *modal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
            auto *titleLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTitle"));
            auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseConfirmButton"));
            QVERIFY(modal && titleLbl && confirmBtn);

            auto *paneA = qobject_cast<TerminalTabPane *>(tabs->widget(0));
            QVERIFY(paneA && paneA->activeTerminal());
            QTRY_VERIFY_WITH_TIMEOUT(paneA->activeTerminal()->hasFocus(), 2000);

            // Auto-dismiss when pending tab itself empties while modal is open
            QTest::keyClick(paneA->activeTerminal(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
            auto *paneD = qobject_cast<TerminalTabPane *>(tabs->widget(1));
            QVERIFY(paneD != nullptr);

            QTest::mouseClick(findCloseButtonForTab(tabs->tabBar(), 1), Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            Q_EMIT paneD->emptied(paneD);
            QTRY_VERIFY_WITH_TIMEOUT(!modal->isVisible(), 2000);
            QVERIFY(win.isVisible());
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(tabs->widget(0), static_cast<QWidget *>(paneA));
            QTRY_VERIFY_WITH_TIMEOUT(paneA->activeTerminal()->hasFocus(), 2000);

            // Open Tab 1 again, show close modal ("Close Tab"), then let Tab 0 exit -> dynamically switches to "Close Window"
            QTest::keyClick(paneA->activeTerminal(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);
            const QPointer<TerminalTabPane> paneB(qobject_cast<TerminalTabPane *>(tabs->widget(1)));
            QVERIFY(paneB);

            QTest::mouseClick(findCloseButtonForTab(tabs->tabBar(), 1), Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(modal->isVisible(), 2000);
            QCOMPARE(titleLbl->text(), QStringLiteral("Close Tab?"));
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Tab"));

            Q_EMIT paneA->emptied(paneA);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 1, 2000);
            QVERIFY(modal->isVisible());
            QCOMPARE(tabs->widget(0), static_cast<QWidget *>(paneB.data()));
            QCOMPARE(titleLbl->text(), QStringLiteral("Close Window?"));
            QCOMPARE(confirmBtn->text(), QStringLiteral("Close Window"));

            QTest::mouseClick(confirmBtn, Qt::LeftButton);
            QTRY_VERIFY_WITH_TIMEOUT(!win.isVisible(), 2000);
            QTRY_VERIFY_WITH_TIMEOUT(paneB.isNull(), 2000);
        }
    }

    [[maybe_unused]] static void testAdaptiveTabBarSizing() {
        MainWindow win;
        win.resize(1000, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *bar = tabs->tabBar();
        QVERIFY(bar != nullptr);
        QCOMPARE(bar->elideMode(), Qt::ElideMiddle);

        auto verifyCloseButtonsInsideTabs = [&](int expectedCount) {
            for (int i = 0; i < expectedCount; ++i) {
                auto *btn = qobject_cast<QAbstractButton *>(bar->tabButton(i, QTabBar::RightSide));
                QVERIFY2(btn != nullptr, qPrintable(QStringLiteral("Missing close button on tab %1").arg(i)));
                QCOMPARE(btn->objectName(), QStringLiteral("tabCloseButton"));
                const QRect tr = bar->tabRect(i);
                const QRect br = btn->geometry();
                if (bar->rect().contains(tr)) {
                    QVERIFY(btn->isVisible());
                }
                QVERIFY2(tr.contains(br),
                         qPrintable(QStringLiteral("Close button %1,%2 %3x%4 outside tab %5,%6 %7x%8")
                                        .arg(br.x()).arg(br.y()).arg(br.width()).arg(br.height())
                                        .arg(tr.x()).arg(tr.y()).arg(tr.width()).arg(tr.height())));
                QVERIFY2(tr.right() - br.right() >= 6,
                         qPrintable(QStringLiteral("Close button too close to right edge: tr.right=%1 br.right=%2")
                                        .arg(tr.right()).arg(br.right())));
            }
        };

        // Short path title must NOT shrink tab below preferred width (200px)
        tabs->setTabText(0, QStringLiteral("~"));
        QApplication::processEvents();
        QCOMPARE(bar->tabRect(0).width(), 200);
        verifyCloseButtonsInsideTabs(1);

        // Verify unhovered close button renders visible bright "×" pixels
        {
            auto *btn0 = qobject_cast<QAbstractButton *>(bar->tabButton(0, QTabBar::RightSide));
            QVERIFY(btn0 != nullptr);
            const QImage btnImg = btn0->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            QVERIFY(!btnImg.isNull());
            int brightGlyphPx = 0;
            for (int y = 0; y < btnImg.height(); ++y) {
                for (int x = 0; x < btnImg.width(); ++x) {
                    const QColor c = btnImg.pixelColor(x, y);
                    if (c.alpha() >= 180 && (c.red() + c.green() + c.blue()) >= 480) {
                        ++brightGlyphPx;
                    }
                }
            }
            QVERIFY2(brightGlyphPx >= 8,
                     qPrintable(QStringLiteral("Unhovered close button lacks visible × glyph pixels (got %1)")
                                    .arg(brightGlyphPx)));
        }

        // Very long path title must stay capped at preferred width (200px)
        tabs->setTabText(0, QStringLiteral("/home/ak/projects/very/deeply/nested/workspace/directory/path"));
        QApplication::processEvents();
        QCOMPARE(bar->tabRect(0).width(), 200);
        verifyCloseButtonsInsideTabs(1);

        // 3 tabs on 1000px window still have plenty of space -> all remain 200px
        for (int i = 0; i < 2; ++i) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), i + 2, 3000);
        }
        tabs->setTabText(1, QStringLiteral("/"));
        tabs->setTabText(2, QStringLiteral("zsh"));
        QApplication::processEvents();
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(bar->tabRect(i).width(), 200);
        }
        verifyCloseButtonsInsideTabs(3);

        // Add 3 more tabs (total 6 -> 1200px > ~970px container): tabs shrink evenly to fit
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_T, kNewTabShortcutMods);
            QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), i + 4, 3000);
        }
        QApplication::processEvents();
        const int shrunkWidth = bar->tabRect(0).width();
        QVERIFY2(shrunkWidth < 200 && shrunkWidth >= 90,
                 qPrintable(QStringLiteral("Expected shrunk width in [90, 200), got %1").arg(shrunkWidth)));
        for (int i = 1; i < 6; ++i) {
            QCOMPARE(bar->tabRect(i).width(), shrunkWidth);
        }
        QVERIFY(shrunkWidth * 6 <= tabs->width());
        verifyCloseButtonsInsideTabs(6);

        // Widening window so 6 * 200 fits restores tabs back to 200px
        win.resize(1400, 600);
        QTRY_COMPARE_WITH_TIMEOUT(bar->tabRect(0).width(), 200, 2000);
        for (int i = 1; i < 6; ++i) {
            QCOMPARE(bar->tabRect(i).width(), 200);
        }
        verifyCloseButtonsInsideTabs(6);

        // Narrowing window below 6 * 90 clamps tabs to minimum floor (90px)
        win.resize(450, 600);
        QTRY_COMPARE_WITH_TIMEOUT(bar->tabRect(0).width(), 90, 2000);
        verifyCloseButtonsInsideTabs(6);
    }

    [[maybe_unused]] static void testTabRenamingModalContextMenusAndSolarForgeChrome() {
        MainWindow win;
        win.resize(1100, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        win.activateWindow();

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *bar = tabs->tabBar();
        QVERIFY(bar != nullptr);
        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        TerminalWidget *term0 = pane0->activeTerminal();
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);
#ifdef Q_OS_WIN
        // Wait for ConPTY's initial shell OSC 0 title + prompt to settle so async shell
        // startup cannot overwrite the synthetic OSC 2 title injected below.
        QTRY_VERIFY_WITH_TIMEOUT(
            !term0->title().isEmpty() && term0->plainTextSnapshot().contains(QLatin1Char('>')),
            kLiveShellTimeoutMs);
        QTest::qWait(80);
#else
        // Wait for the POSIX shell's initial rc/prompt (e.g. Debian/Ubuntu default .bashrc
        // PS1 OSC 0 title) to settle before injecting synthetic OSC 2 title changes below.
        QTest::keyClicks(term0, QStringLiteral("printf '%s%s\\n' __RENAME_ READY__"));
        QTest::keyClick(term0, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(
            term0->plainTextSnapshot().contains(QLatin1String("__RENAME_READY__")),
            kLiveShellTimeoutMs);
        QTest::qWait(100);
#endif

        auto *renameModal = win.findChild<QWidget *>(QStringLiteral("tabRenameModal"));
        auto *renameInput = win.findChild<QLineEdit *>(QStringLiteral("tabRenameInput"));
        auto *renameResetBtn = win.findChild<QPushButton *>(QStringLiteral("tabRenameResetButton"));
        auto *renameSaveBtn = win.findChild<QPushButton *>(QStringLiteral("tabRenameSaveButton"));
        QVERIFY(renameModal && renameInput && renameResetBtn && renameSaveBtn);
        QVERIFY(!renameModal->isVisible());

        // 1. Ctrl+Shift+A opens rename modal; Escape cancels and restores terminal focus
        QTest::keyClick(term0, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        QVERIFY(!renameResetBtn->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(renameInput->hasFocus(), 2000);
        QVERIFY(!win.grab().toImage().isNull());

        QTest::keyClick(renameInput, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QVERIFY(!pane0->hasCustomTitle());
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // 2. Double-clicking tab opens rename modal; saving sets persistent custom title
        const QPoint tab0Center = bar->tabRect(0).center();
        QTest::mouseDClick(bar, Qt::LeftButton, Qt::NoModifier, tab0Center);
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        renameInput->setText(QStringLiteral("API Server"));
        QTest::keyClick(renameInput, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QVERIFY(pane0->hasCustomTitle());
        QCOMPARE(pane0->customTitle(), QStringLiteral("API Server"));
        QCOMPARE(tabs->tabText(0), QStringLiteral("API Server"));
        QVERIFY(win.windowTitle().startsWith(QLatin1String("API Server")));
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // Dynamic shell OSC 2 title changes must NOT overwrite a custom tab name
        term0->feedVtBytes(QByteArrayLiteral("\x1b]2;/tmp/dynamic-shell-title\x07"));
        QApplication::processEvents();
        QCOMPARE(tabs->tabText(0), QStringLiteral("API Server"));

        // 3. Re-opening rename modal exposes Reset button; clicking Reset restores live shell title
        QTest::keyClick(term0, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        QVERIFY(renameResetBtn->isVisible());
        QTest::mouseClick(renameResetBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QVERIFY(!pane0->hasCustomTitle());
        QCOMPARE(tabs->tabText(0), QStringLiteral("/tmp/dynamic-shell-title"));
        QTRY_VERIFY_WITH_TIMEOUT(term0->hasFocus(), 2000);

        // 4. Tab bar right-click opens Solar Forge context menu with Rename / Duplicate / Close
        QContextMenuEvent tabCtxEv(QContextMenuEvent::Mouse, tab0Center, bar->mapToGlobal(tab0Center));
        QCoreApplication::sendEvent(bar, &tabCtxEv);
        auto *tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"));
        QTRY_VERIFY_WITH_TIMEOUT((tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr &&
                                     tabMenu->isVisible(),
                                 2000);
        QVERIFY(tabMenu->styleSheet().contains(QLatin1String("#FFD300")));
        bool hasRenameInTabMenu = false;
        bool hasDuplicateInTabMenu = false;
        QAction *dupAction = nullptr;
        for (QAction *act : tabMenu->actions()) {
            if (act->text().contains(QLatin1String("Rename Tab"))) {
                hasRenameInTabMenu = true;
            }
            if (act->text().contains(QLatin1String("Duplicate Tab"))) {
                hasDuplicateInTabMenu = true;
                dupAction = act;
            }
        }
        QVERIFY(hasRenameInTabMenu);
        QVERIFY(hasDuplicateInTabMenu);
        QVERIFY(dupAction != nullptr);
        dupAction->trigger();
        tabMenu->close();
        QTRY_COMPARE_WITH_TIMEOUT(tabs->count(), 2, 3000);

        // Switching tabs drives sliding Solar Forge active indicator & paints cleanly
        tabs->setCurrentIndex(0);
        QApplication::processEvents();
        tabs->setCurrentIndex(1);
        QApplication::processEvents();
        QVERIFY(!win.grab().toImage().isNull());

        // 5. Terminal right-click opens Solar Forge menu with Rename Tab… wired to rename modal
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs->widget(1));
        QVERIFY(pane1 && pane1->activeTerminal());
        TerminalWidget *term1 = pane1->activeTerminal();
        QTest::mouseClick(term1, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *termMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((termMenu = term1->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     termMenu->isVisible(),
                                 2000);
        QVERIFY(termMenu->styleSheet().contains(QLatin1String("#FFD300")));
        auto *paneSplitsMenu = termMenu->findChild<QMenu *>(QStringLiteral("paneSplitsSubMenu"));
        QVERIFY(paneSplitsMenu != nullptr);
        QAction *termRenameAct = nullptr;
        for (QAction *act : paneSplitsMenu->actions()) {
            if (act->text().contains(QLatin1String("Rename Tab"))) {
                termRenameAct = act;
                break;
            }
        }
        QVERIFY(termRenameAct != nullptr);
        termMenu->close();
        termRenameAct->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(renameModal->isVisible(), 2000);
        renameInput->setText(QStringLiteral("Logs"));
        QTest::mouseClick(renameSaveBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!renameModal->isVisible(), 2000);
        QCOMPARE(tabs->tabText(1), QStringLiteral("Logs"));

        // 6. Reordering tabs keeps custom close buttons inside tabs and dynamically targets moved tab
        bar->moveTab(1, 0);
        QApplication::processEvents();
        QCOMPARE(tabs->tabText(0), QStringLiteral("Logs"));
        auto *movedCloseBtn = qobject_cast<QAbstractButton *>(bar->tabButton(0, QTabBar::RightSide));
        QVERIFY(movedCloseBtn != nullptr);
        QVERIFY(bar->tabRect(0).contains(movedCloseBtn->geometry()));
        QTest::mouseClick(movedCloseBtn, Qt::LeftButton);
        auto *closeModal = win.findChild<QWidget *>(QStringLiteral("tabCloseConfirmModal"));
        auto *closeTargetLbl = win.findChild<QLabel *>(QStringLiteral("tabCloseModalTarget"));
        auto *closeCancelBtn = win.findChild<QPushButton *>(QStringLiteral("tabCloseCancelButton"));
        QVERIFY(closeModal && closeTargetLbl && closeCancelBtn);
        QTRY_VERIFY_WITH_TIMEOUT(closeModal->isVisible(), 2000);
        QVERIFY(closeTargetLbl->text().contains(QLatin1String("Logs")));
        QTest::mouseClick(closeCancelBtn, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!closeModal->isVisible(), 2000);
    }

    [[maybe_unused]] static void testLeakedTuiModesSanitizedOnCommandEndAndSoftReset() {
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(760, 260);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QByteArray ptyBytes;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) {
            ptyBytes.append(b);
        });

        auto pressAndRelease = [&](int qtKey, Qt::KeyboardModifiers mods, const QString &text = {}) -> QByteArray {
            ptyBytes.clear();
            QKeyEvent press(QEvent::KeyPress, qtKey, mods, text);
            QCoreApplication::sendEvent(&term, &press);
            QKeyEvent release(QEvent::KeyRelease, qtKey, mods, text);
            QCoreApplication::sendEvent(&term, &release);
            return ptyBytes;
        };

        // Baseline primary screen scrollback content that must survive sanitization & soft reset
        term.feedVtBytes(QByteArrayLiteral("PRIMARY_SCROLLBACK_MARKER\r\n"));
        QVERIFY(term.plainTextSnapshot().contains(QLatin1String("PRIMARY_SCROLLBACK_MARKER")));

        // 1. Simulate remote TUI killed mid-session over SSH (alt screen + Kitty flags=15 + modifyOtherKeys=2 + mouse + focus + paste)
        term.feedVtBytes(QByteArrayLiteral(
            "\x1b[?1049h\x1b[>15u\x1b[>4;2m\x1b[?1002h\x1b[?1006h\x1b[?1004h\x1b[?2004h\x1b[?25l"
            "REMOTE_TUI_ALT_SCREEN"));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier),
                 QByteArrayLiteral("\x1b[1;1:1A\x1b[1;1:3A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")),
                 QByteArrayLiteral("\x1b[108;5u\x1b[108;5:3u"));
        QCOMPARE(pressAndRelease(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")),
                 QByteArrayLiteral("\x1b[13u\x1b[13;1:3u"));

        // 2. Local zsh returns from dead SSH with OSC 133;D;255 + OSC 133;A + prompt + bracketed paste in ONE read chunk
        term.feedVtBytes(QByteArrayLiteral(
            "\x1b]133;D;255\x07\x1b]133;A;cl=line\x07LOCAL_PROMPT$ \x1b]133;B\x07\x1b[?2004h"));

        const QString snapAfterReturn = term.plainTextSnapshot();
        QVERIFY(snapAfterReturn.contains(QLatin1String("PRIMARY_SCROLLBACK_MARKER")));
        QVERIFY(snapAfterReturn.contains(QLatin1String("LOCAL_PROMPT$")));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier), QByteArrayLiteral("\x1b[A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")), QByteArrayLiteral("\x0c"));
        QCOMPARE(pressAndRelease(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")), QByteArrayLiteral("\r"));

        // Focus events must be disabled after sanitization
        ptyBytes.clear();
        {
            QFocusEvent fin(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &fin);
        }
        QVERIFY(ptyBytes.isEmpty());

        // Bracketed paste enabled AFTER OSC 133;D in the same chunk must still be active
        ptyBytes.clear();
        term.pasteText(QStringLiteral("hello"));
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[200~hello\x1b[201~"));

        // 3. Repeated OSC 133;A prompt redraw (e.g. p10k async refresh) without OSC 133;D must NOT reset active prompt modes
        term.feedVtBytes(QByteArrayLiteral("\x1b]133;A;cl=line\x07LOCAL_PROMPT$ \x1b]133;B\x07"));
        ptyBytes.clear();
        term.pasteText(QStringLiteral("still_bracketed"));
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[200~still_bracketed\x1b[201~"));

        // 4. 7-bit ST-terminated OSC 133;D split right between ESC and '\' across chunks also sanitizes before prompt
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049h\x1b[>7u\x1b[>4;2m\x1b]133;D;1\x1b"));
        term.feedVtBytes(QByteArrayLiteral("\\\x1b]133;A\x07" "AFTER_ST_PROMPT$ \x1b]133;B\x07"));
        QVERIFY(term.plainTextSnapshot().contains(QLatin1String("AFTER_ST_PROMPT$")));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier), QByteArrayLiteral("\x1b[A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")), QByteArrayLiteral("\x0c"));

        // 5. Manual Ctrl+Shift+K soft reset clears leaked modes + unfinished OSC without wiping primary scrollback
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049h\x1b[>15u\x1b[>4;2m\x1b[?1002h\x1b[?1006h\x1b[?1004h\x1b]2;unterminated"));
        QTest::keyClick(&term, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(term.plainTextSnapshot().contains(QLatin1String("PRIMARY_SCROLLBACK_MARKER")));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier), QByteArrayLiteral("\x1b[A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")), QByteArrayLiteral("\x0c"));
        QCOMPARE(pressAndRelease(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")), QByteArrayLiteral("\r"));
        ptyBytes.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, QPoint(40, 40));
        QVERIFY(!ptyBytes.contains("\x1b[<"));

        // Context menu exposes "Reset Input Modes" alongside "Clear / Reset Terminal"
        QTest::mouseClick(&term, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *termMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((termMenu = term.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     termMenu->isVisible(),
                                 2000);
        auto *terminalSubMenu = termMenu->findChild<QMenu *>(QStringLiteral("terminalSubMenu"));
        QVERIFY(terminalSubMenu != nullptr);
        bool hasSoftReset = false;
        for (QAction *act : terminalSubMenu->actions()) {
            if (act->text().contains(QLatin1String("Reset Input Modes"))) {
                hasSoftReset = true;
                break;
            }
        }
        termMenu->close();
        QVERIFY(hasSoftReset);
    }

    [[maybe_unused]] static void testKittyGraphicsVirtualPlaceholdersOsc1337AndInspector() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        MainWindow win(tmpDir.path());
        win.resize(920, 560);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);

        TerminalWidget term(tmpDir.path(), &win, /*startShell=*/false);
        term.setGeometry(20, 60, 820, 380);
        term.show();
        term.raise();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        auto cellCenter = [&](int col, int row) {
            return QPoint(pad.x() + col * cw + cw / 2, pad.y() + row * ch + ch / 2);
        };

        auto encodePngBase64 = [](int w, int h, const QColor &fillCol) -> QByteArray {
            QImage src(w, h, QImage::Format_RGBA8888);
            src.fill(fillCol);
            QByteArray pngBytes;
            QBuffer buf(&pngBytes);
            buf.open(QIODevice::WriteOnly);
            src.save(&buf, "PNG");
            return pngBytes.toBase64();
        };

        // 1. Kitty f=100 PNG virtual placement (U=1) + U+10EEEE placeholder cells (Swarm board layout)
        //    Place two separate 4x2 avatars sharing imageId=7 (placementId=0) at cols 0..3 and cols 24..27
        const QByteArray magentaPngB64 = encodePngBase64(cw * 4, ch * 2, QColor(0xFF, 0x00, 0xCC));
        const QString row0Placeholders = QStringLiteral(
            "\U0010EEEE\u0305\u0305\U0010EEEE\u0305\u030d\U0010EEEE\u0305\u030e\U0010EEEE\u0305\u0310");
        const QString row1Placeholders = QStringLiteral(
            "\U0010EEEE\u030d\u0305\U0010EEEE\u030d\u030d\U0010EEEE\u030d\u030e\U0010EEEE\u030d\u0310");

        QByteArray swarmSeq;
        swarmSeq.append("\x1b_Ga=T,U=1,f=100,i=7,c=4,r=2,q=2;");
        swarmSeq.append(magentaPngB64);
        swarmSeq.append("\x1b\\");
        swarmSeq.append("\x1b[38;2;0;0;7m");
        swarmSeq.append(row0Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  SwarmHeader        \x1b[38;2;0;0;7m");
        swarmSeq.append(row0Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  SecondAvatar\r\n\x1b[38;2;0;0;7m");
        swarmSeq.append(row1Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  Active             \x1b[38;2;0;0;7m");
        swarmSeq.append(row1Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  Working\r\n");
        term.feedVtBytes(swarmSeq);

        // Two 4x2 virtual blocks -> 4 single-row virtual placement slices
        QCOMPARE(term.visibleImagePlacementCount(), 4);

        const QString swarmPlain = term.plainTextSnapshot();
        QVERIFY(swarmPlain.contains(QLatin1String("SwarmHeader")));
        QVERIFY(swarmPlain.contains(QLatin1String("SecondAvatar")));
        QVERIFY(!swarmPlain.contains(QChar(QChar::highSurrogate(0x10EEEEU))));
        QVERIFY(!swarmPlain.contains(QChar(0x0305)));
        QVERIFY(!swarmPlain.contains(QChar(0x030D)));

        // Placeholder cells must not trigger false-positive regex links
        QVERIFY(!GhosttyUnionLink::resolveAt(
                     nullptr, 80, 24, 0, 0, tmpDir.path())
                     .isValid());

        const QImage grab1 = term.grab().toImage();
        const qreal dpr = grab1.devicePixelRatio();
        auto sampleAt = [&](const QPoint &pt) {
            return grab1.pixelColor(static_cast<int>(std::lround(pt.x() * dpr)),
                                    static_cast<int>(std::lround(pt.y() * dpr)));
        };
        const QColor avatarPx = sampleAt(cellCenter(1, 0));
        QVERIFY2(avatarPx.red() > 200 && avatarPx.blue() > 150 && avatarPx.green() < 45,
                 qPrintable(QStringLiteral("Expected magenta virtual image pixel, got %1").arg(avatarPx.name())));

        // 2. 5-layer z-ordering: BELOW_TEXT (z=-1) keeps foreground text readable above image,
        //    whereas ABOVE_TEXT (z=+5) covers text; deleting images (a=d) clears placements even with DIRTY_FALSE.
        const QByteArray navyPngB64 = encodePngBase64(cw * 6, ch, QColor(0x08, 0x18, 0x48));
        QByteArray belowTextSeq;
        belowTextSeq.append("\x1b[4;1H\x1b[38;2;255;255;255m████████");
        belowTextSeq.append("\x1b[4;1H\x1b_Ga=T,f=100,i=10,c=6,r=1,z=-1,C=1,q=2;");
        belowTextSeq.append(navyPngB64);
        belowTextSeq.append("\x1b\\");
        term.feedVtBytes(belowTextSeq);
        {
            const QImage grabBelow = term.grab().toImage();
            const QColor fgOverImg = grabBelow.pixelColor(
                static_cast<int>(std::lround(cellCenter(1, 3).x() * grabBelow.devicePixelRatio())),
                static_cast<int>(std::lround(cellCenter(1, 3).y() * grabBelow.devicePixelRatio())));
            QVERIFY2(fgOverImg.red() > 230 && fgOverImg.green() > 230 && fgOverImg.blue() > 230,
                     qPrintable(QStringLiteral("BELOW_TEXT image obscured foreground glyph: %1").arg(fgOverImg.name())));
        }

        const QByteArray goldPngB64 = encodePngBase64(cw * 4, ch * 2, QColor(0xFF, 0xD3, 0x00));
        QByteArray layerSeq;
        layerSeq.append("\x1b[6;1H\x1b[38;2;0;0;0m████████"); // solid black block glyphs on row 5 (1-based row 6)
        layerSeq.append("\x1b[6;1H\x1b_Ga=T,f=100,i=11,c=4,r=1,z=5,C=1,q=2;");
        layerSeq.append(goldPngB64);
        layerSeq.append("\x1b\\");
        term.feedVtBytes(layerSeq);
        QCOMPARE(term.visibleImagePlacementCount(), 6);

        const QImage grabAbove = term.grab().toImage();
        const QColor abovePx = grabAbove.pixelColor(
            static_cast<int>(std::lround(cellCenter(1, 5).x() * grabAbove.devicePixelRatio())),
            static_cast<int>(std::lround(cellCenter(1, 5).y() * grabAbove.devicePixelRatio())));
        QVERIFY2(abovePx.red() > 220 && abovePx.green() > 180 && abovePx.blue() < 40,
                 qPrintable(QStringLiteral("ABOVE_TEXT gold image did not cover black block glyph: %1").arg(abovePx.name())));

        // Delete screen placements (d=A) without touching text cells -> removes fixed i=10 & i=11 (6 -> 4),
        // uncovers black block glyph even with RENDER_STATE_DIRTY_FALSE, and keeps virtual U=1 i=7 until d=I,i=7.
        term.feedVtBytes(QByteArrayLiteral("\x1b_Ga=d,d=A,q=2;\x1b\\"));
        QCOMPARE(term.visibleImagePlacementCount(), 4);
        const QImage grabAfterDel = term.grab().toImage();
        const QColor uncoveredPx = grabAfterDel.pixelColor(
            static_cast<int>(std::lround(cellCenter(1, 5).x() * grabAfterDel.devicePixelRatio())),
            static_cast<int>(std::lround(cellCenter(1, 5).y() * grabAfterDel.devicePixelRatio())));
        QVERIFY2(uncoveredPx.red() < 20 && uncoveredPx.green() < 20 && uncoveredPx.blue() < 20,
                 qPrintable(QStringLiteral("Deleted image remained on screen: %1").arg(uncoveredPx.name())));

        term.feedVtBytes(QByteArrayLiteral("\x1b_Ga=d,d=I,i=7,q=2;\x1b\\"));
        QCOMPARE(term.visibleImagePlacementCount(), 0);

        // 3. iTerm2 OSC 1337 ; File=inline=1:<base64> multi-protocol bridge (split across chunks + 7-bit ST, zero PTY replies)
        QByteArray ptyOut;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyOut.append(b); });

        const QByteArray emeraldPngB64 = encodePngBase64(36, 36, QColor(0x10, 0xD8, 0x76));
        const qsizetype halfB64 = emeraldPngB64.size() / 2;
        QByteArray oscChunk1("\x1b[1;1H\x1b]1337;File=width=4;height=2;preserveAspectRatio=0;inline=1:");
        oscChunk1.append(emeraldPngB64.left(halfB64));
        QByteArray oscChunk2(emeraldPngB64.mid(halfB64));
        oscChunk2.append("\x1b");
        term.feedVtBytes(oscChunk1);
        term.feedVtBytes(oscChunk2);
        term.feedVtBytes(QByteArrayLiteral("\\"));

        QVERIFY(ptyOut.isEmpty());
        QCOMPARE(term.visibleImagePlacementCount(), 1);
        const QImage grabOsc = term.grab().toImage();
        const QColor emeraldPx = grabOsc.pixelColor(
            static_cast<int>(std::lround(cellCenter(1, 0).x() * grabOsc.devicePixelRatio())),
            static_cast<int>(std::lround(cellCenter(1, 0).y() * grabOsc.devicePixelRatio())));
        QVERIFY2(emeraldPx.green() > 180 && emeraldPx.red() < 50,
                 qPrintable(QStringLiteral("OSC 1337 inline image did not render emerald pixel: %1").arg(emeraldPx.name())));

        // 4. Solar Forge interactive image UX: Ctrl+Hover, context menu Copy/Save, and Ctrl+Click Lightbox under mouse tracking
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1000h\x1b[?1006h")); // TUI mouse tracking enabled
        ptyOut.clear();

        const QPoint imgPt = cellCenter(1, 0);
        QMouseEvent ctrlHover(QEvent::MouseMove, QPointF(imgPt), QPointF(term.mapToGlobal(imgPt)),
                              Qt::NoButton, Qt::NoButton, Qt::ControlModifier);
        QCoreApplication::sendEvent(&term, &ctrlHover);
        QVERIFY(term.hasHoveredImage());
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);

        // Shift+RightClick opens Solar Forge context menu with Inspect / Copy / Save Image actions
        QTest::mouseClick(&term, Qt::RightButton, Qt::ShiftModifier, imgPt);
        QMenu *imgMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((imgMenu = term.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     imgMenu->isVisible(),
                                 2000);
        QAction *copyImgAct = nullptr;
        QAction *inspectImgAct = nullptr;
        for (QAction *act : imgMenu->actions()) {
            if (act->text().contains(QLatin1String("Copy Image"))) {
                copyImgAct = act;
            } else if (act->text().contains(QLatin1String("Inspect Image"))) {
                inspectImgAct = act;
            }
        }
        QVERIFY(copyImgAct != nullptr);
        QVERIFY(inspectImgAct != nullptr);
        copyImgAct->trigger();
        imgMenu->close();

        const QImage clipImg = QApplication::clipboard()->image(QClipboard::Clipboard);
        QCOMPARE(clipImg.size(), QSize(36, 36));
        QVERIFY(clipImg.pixelColor(18, 18).green() > 180);

        const QString savedPath = tmpDir.filePath(QStringLiteral("exported.png"));
        QVERIFY(term.saveKittyImageToFile(0xF0000001U, savedPath));
        QCOMPARE(QImage(savedPath).size(), QSize(36, 36));

        // Ctrl+Click opens Solar Forge Image Lightbox without leaking SGR mouse click to PTY; Escape closes it
        ptyOut.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, imgPt);
        QVERIFY(ptyOut.isEmpty());

        QWidget *lightbox = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((lightbox = win.findChild<QWidget *>(QStringLiteral("imagePreviewLightbox"))) != nullptr &&
                                     lightbox->isVisible(),
                                 2000);
        auto *zoomInBtn = lightbox->findChild<QPushButton *>(QStringLiteral("lightboxZoomInButton"));
        QVERIFY(zoomInBtn != nullptr);
        QTest::mouseClick(zoomInBtn, Qt::LeftButton);
        QVERIFY(!lightbox->grab().toImage().isNull());

        QTest::keyClick(lightbox, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(win.findChild<QWidget *>(QStringLiteral("imagePreviewLightbox")) == nullptr, 2000);
    }

    [[maybe_unused]] static void testConfiguredDesktopLauncherAndWaylandIdentity() {
#if !defined(Q_OS_LINUX)
        QSKIP("FreeDesktop .desktop launcher check is Linux-only");
#endif
        QString desktopPath = QString::fromLocal8Bit(qgetenv("GHOSTTY_UNION_BUILD_DESKTOP"));
        if (desktopPath.isEmpty()) {
            desktopPath = QDir(QCoreApplication::applicationDirPath())
                              .filePath(QStringLiteral("ghostty-union.desktop"));
        }
        QVERIFY(!desktopPath.isEmpty());
        QFile f(desktopPath);
        QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), "Configured ghostty-union.desktop missing");
        const QString content = QString::fromUtf8(f.readAll());
        QVERIFY(!content.contains(QLatin1String("@GHOSTTY_UNION_")));
        QVERIFY(content.contains(QLatin1String("TryExec=/")));
        QVERIFY(content.contains(QLatin1String("Exec=/")));
        QVERIFY(content.contains(QLatin1String("StartupWMClass=ghostty-union")));
        QVERIFY(content.contains(QLatin1String("X-TerminalArgDir=--working-directory=")));
    }

    [[maybe_unused]] static void testTerminalThemeSolarForgeAndSwitching() {
        using GhosttyUnionTheme::TerminalThemeId;

        bool ok = false;
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("solar-forge"), &ok), TerminalThemeId::SolarForge);
        QVERIFY(ok);
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("Solar Forge"), &ok), TerminalThemeId::SolarForge);
        QVERIFY(ok);
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("Ollie"), &ok), TerminalThemeId::Ollie);
        QVERIFY(ok);
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("unknown-theme"), &ok), TerminalThemeId::SolarForge);
        QVERIFY(!ok);

        // Standalone TerminalWidget defaults to Solar Forge palette
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(400, 240);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));
        term.feedVtBytes(QByteArrayLiteral("hello\r\n"));

        QCOMPARE(term.terminalTheme(), TerminalThemeId::SolarForge);
        const auto sfColors = term.renderColorsForTesting();
        QCOMPARE(sfColors.background.r, GhosttyUnionTheme::kSolarForgeBackground.r);
        QCOMPARE(sfColors.background.g, GhosttyUnionTheme::kSolarForgeBackground.g);
        QCOMPARE(sfColors.background.b, GhosttyUnionTheme::kSolarForgeBackground.b);
        QCOMPARE(sfColors.foreground.r, GhosttyUnionTheme::kSolarForgeForeground.r);
        QCOMPARE(sfColors.foreground.g, GhosttyUnionTheme::kSolarForgeForeground.g);
        QCOMPARE(sfColors.foreground.b, GhosttyUnionTheme::kSolarForgeForeground.b);
        QVERIFY(sfColors.cursor_has_value);
        QCOMPARE(sfColors.cursor.r, GhosttyUnionTheme::kSolarForgeCursor.r);
        QCOMPARE(sfColors.cursor.g, GhosttyUnionTheme::kSolarForgeCursor.g);
        QCOMPARE(sfColors.cursor.b, GhosttyUnionTheme::kSolarForgeCursor.b);
        QCOMPARE(sfColors.palette[9].r, GhosttyUnionTheme::kSolarForgeAnsi16[9].r);
        QCOMPARE(sfColors.palette[9].g, GhosttyUnionTheme::kSolarForgeAnsi16[9].g);
        QCOMPARE(sfColors.palette[9].b, GhosttyUnionTheme::kSolarForgeAnsi16[9].b);

        // Switching to Ollie updates libghostty-vt colors live
        term.setTerminalTheme(TerminalThemeId::Ollie);
        QCOMPARE(term.terminalTheme(), TerminalThemeId::Ollie);
        const auto ollieColors = term.renderColorsForTesting();
        QCOMPARE(ollieColors.background.r, GhosttyUnionTheme::kOllieBackground.r);
        QCOMPARE(ollieColors.background.g, GhosttyUnionTheme::kOllieBackground.g);
        QCOMPARE(ollieColors.background.b, GhosttyUnionTheme::kOllieBackground.b);
        QCOMPARE(ollieColors.cursor.r, GhosttyUnionTheme::kOllieCursor.r);
        QCOMPARE(ollieColors.cursor.g, GhosttyUnionTheme::kOllieCursor.g);
        QCOMPARE(ollieColors.cursor.b, GhosttyUnionTheme::kOllieCursor.b);

        // Context menu exposes Terminal Theme submenu with Solar Forge & Ollie
        QTest::mouseClick(&term, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *ctxMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((ctxMenu = term.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     ctxMenu->isVisible(),
                                 2000);
        auto *themeMenu = ctxMenu->findChild<QMenu *>(QStringLiteral("terminalThemeMenu"));
        QVERIFY(themeMenu != nullptr);
        QAction *sfAct = nullptr;
        QAction *ollieAct = nullptr;
        for (QAction *act : themeMenu->actions()) {
            if (act->text() == QLatin1String("Solar Forge")) {
                sfAct = act;
            } else if (act->text() == QLatin1String("Ollie")) {
                ollieAct = act;
            }
        }
        QVERIFY(sfAct != nullptr);
        QVERIFY(ollieAct != nullptr);
        QVERIFY(!sfAct->isChecked());
        QVERIFY(ollieAct->isChecked());

        sfAct->trigger();
        ctxMenu->close();
        QCOMPARE(term.terminalTheme(), TerminalThemeId::SolarForge);

        // MainWindow propagates theme across splits without mutating user settings when persist=false
        MainWindow win(QString(), nullptr, TerminalThemeId::Ollie);
        QCOMPARE(win.terminalTheme(), TerminalThemeId::Ollie);
        auto *pane = win.findChild<TerminalTabPane *>();
        QVERIFY(pane != nullptr);
        QVERIFY(pane->activeTerminal() != nullptr);
        QCOMPARE(pane->activeTerminal()->terminalTheme(), TerminalThemeId::Ollie);

        win.setTerminalTheme(TerminalThemeId::SolarForge, /*persist=*/false);
        QCOMPARE(win.terminalTheme(), TerminalThemeId::SolarForge);
        QCOMPARE(pane->activeTerminal()->terminalTheme(), TerminalThemeId::SolarForge);
    }

    [[maybe_unused]] static void testSessionStateJsonAndSplitTreeRestore() {
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString dirA = QDir(rootTmp.path()).filePath(QStringLiteral("alpha"));
        const QString dirB = QDir(rootTmp.path()).filePath(QStringLiteral("beta"));
        const QString dirC = QDir(rootTmp.path()).filePath(QStringLiteral("gamma"));
        QVERIFY(QDir().mkpath(dirA));
        QVERIFY(QDir().mkpath(dirB));
        QVERIFY(QDir().mkpath(dirC));

        // Missing directory falls back to home
        const QString missingDir = QDir(rootTmp.path()).filePath(QStringLiteral("does-not-exist"));
        QCOMPARE(resolveRestoredCwd(missingDir), QDir::homePath());
        QCOMPARE(resolveRestoredCwd(dirA), QFileInfo(dirA).absoluteFilePath());

        // Build nested horizontal + vertical split tree across 2 tabs
        SessionSplitNode leafA{SessionSplitNode::Type::Terminal, dirA, false, Qt::Horizontal, {}, {}};
        SessionSplitNode leafB{SessionSplitNode::Type::Terminal, dirB, true, Qt::Horizontal, {}, {}};
        SessionSplitNode leafC{SessionSplitNode::Type::Terminal, dirC, false, Qt::Horizontal, {}, {}};

        SessionSplitNode rightVert;
        rightVert.type = SessionSplitNode::Type::Split;
        rightVert.orientation = Qt::Vertical;
        rightVert.ratios = {0.35, 0.65};
        rightVert.children = {leafB, leafC};

        SessionSplitNode tab0Root;
        tab0Root.type = SessionSplitNode::Type::Split;
        tab0Root.orientation = Qt::Horizontal;
        tab0Root.ratios = {0.4, 0.6};
        tab0Root.children = {leafA, rightVert};

        SessionTabState tab0;
        tab0.customTitle = QStringLiteral("Workspace");
        tab0.zoomed = false;
        tab0.root = tab0Root;

        SessionTabState tab1;
        tab1.customTitle = QStringLiteral("Logs");
        tab1.root = SessionSplitNode{SessionSplitNode::Type::Terminal, dirC, true, Qt::Horizontal, {}, {}};

        SessionWindowState winState;
        winState.activeTabIndex = 0;
        winState.tabs = {tab0, tab1};

        SessionState session;
        session.version = 1;
        session.windows = {winState};

        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        QVERIFY(saveToFile(session, sessionPath));

        const auto loaded = loadFromFile(sessionPath);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->windows.size(), 1);
        QCOMPARE(loaded->windows[0].tabs.size(), 2);
        QCOMPARE(loaded->windows[0].tabs[0].customTitle, QStringLiteral("Workspace"));
        QCOMPARE(loaded->windows[0].tabs[0].terminalCount(), 3);
        QCOMPARE(loaded->windows[0].tabs[0].root.orientation, Qt::Horizontal);
        QCOMPARE(loaded->windows[0].tabs[0].root.children.size(), 2);
        QCOMPARE(loaded->windows[0].tabs[0].root.children[1].orientation, Qt::Vertical);

        // Restore into a real MainWindow and verify tabs, splits, custom titles, active pane, and CWDs
        MainWindow restoredWin(loaded->windows[0], nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
        restoredWin.resize(1000, 700);
        restoredWin.show();
        QCoreApplication::processEvents();

        auto *tabs = restoredWin.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Workspace"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("Logs"));

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 != nullptr);
        QCOMPARE(pane0->terminalCount(), 3);
        QVERIFY(pane0->activeTerminal() != nullptr);
        QCOMPARE(pane0->activeTerminal()->currentWorkingDirectory(), QFileInfo(dirB).absoluteFilePath());

        // Capture back and verify round-trip topology
        const SessionWindowState recaptured = restoredWin.captureSessionState();
        QCOMPARE(recaptured.tabs.size(), 2);
        QCOMPARE(recaptured.tabs[0].customTitle, QStringLiteral("Workspace"));
        QCOMPARE(recaptured.tabs[0].terminalCount(), 3);
        QCOMPARE(recaptured.tabs[0].root.type, SessionSplitNode::Type::Split);
        QCOMPARE(recaptured.tabs[0].root.orientation, Qt::Horizontal);
        QCOMPARE(recaptured.tabs[0].root.children[1].type, SessionSplitNode::Type::Split);
        QCOMPARE(recaptured.tabs[0].root.children[1].orientation, Qt::Vertical);
        QCOMPARE(recaptured.tabs[1].customTitle, QStringLiteral("Logs"));
    }

    [[maybe_unused]] static void testSessionSaveModalSingleAndMultiWindowArray() {
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString dir1 = QDir(rootTmp.path()).filePath(QStringLiteral("win1"));
        const QString dir2 = QDir(rootTmp.path()).filePath(QStringLiteral("win2"));
        QVERIFY(QDir().mkpath(dir1));
        QVERIFY(QDir().mkpath(dir2));

        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        const QByteArray prevEnv = qgetenv("GHOSTTY_UNION_SESSION_PATH");
        qputenv("GHOSTTY_UNION_SESSION_PATH", sessionPath.toUtf8());
        auto restoreEnv = qScopeGuard([&prevEnv]() {
            if (prevEnv.isEmpty()) {
                qunsetenv("GHOSTTY_UNION_SESSION_PATH");
            } else {
                qputenv("GHOSTTY_UNION_SESSION_PATH", prevEnv);
            }
            MainWindow::resetMultiWindowSessionSavedFlagForTesting();
        });
        MainWindow::resetMultiWindowSessionSavedFlagForTesting();

        // 1. Single window: Cancel keeps window open and does not create session file
        {
            MainWindow win(dir1, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win.show();
            QCoreApplication::processEvents();

            win.requestCloseWithSessionPrompt();
            auto *modal = win.findChild<QWidget *>(QStringLiteral("sessionSaveModal"));
            QVERIFY(modal != nullptr);
            QVERIFY(modal->isVisible());

            auto *cancelBtn = modal->findChild<QPushButton *>(QStringLiteral("sessionSaveCancelButton"));
            QVERIFY(cancelBtn != nullptr);
            cancelBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!modal->isVisible());
            QVERIFY(win.isVisible());
            QVERIFY(!QFile::exists(sessionPath));

            // 2. Single window: Save & Close writes 1-window session and closes
            win.requestCloseWithSessionPrompt();
            QVERIFY(modal->isVisible());
            auto *saveBtn = modal->findChild<QPushButton *>(QStringLiteral("sessionSaveConfirmButton"));
            QVERIFY(saveBtn != nullptr);
            QCOMPARE(saveBtn->text(), QStringLiteral("Save && Close"));
            saveBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!win.isVisible());
            const auto saved = loadFromFile(sessionPath);
            QVERIFY(saved.has_value());
            QCOMPARE(saved->windows.size(), 1);
            QCOMPARE(saved->windows[0].tabs.size(), 1);
            QCOMPARE(saved->windows[0].tabs[0].root.cwd, QFileInfo(dir1).absoluteFilePath());
        }

        // 3. Multiple open windows: prompt offers Save All (2) and writes a 2-window array
        QVERIFY(clearSessionFile(sessionPath));
        MainWindow::resetMultiWindowSessionSavedFlagForTesting();
        {
            MainWindow win1(dir1, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            MainWindow win2(dir2, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win1.show();
            win2.show();
            QCoreApplication::processEvents();

            QCOMPARE(MainWindow::openWindows().size(), 2);

            win1.requestCloseWithSessionPrompt();
            auto *modal1 = win1.findChild<QWidget *>(QStringLiteral("sessionSaveModal"));
            QVERIFY(modal1 != nullptr);
            QVERIFY(modal1->isVisible());

            auto *saveAllBtn = modal1->findChild<QPushButton *>(QStringLiteral("sessionSaveConfirmButton"));
            QVERIFY(saveAllBtn != nullptr);
            QCOMPARE(saveAllBtn->text(), QStringLiteral("Save All (2)"));
            saveAllBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!win1.isVisible());
            const auto saved = loadFromFile(sessionPath);
            QVERIFY(saved.has_value());
            QCOMPARE(saved->windows.size(), 2);

            // Closing win2 with Don't Save preserves the 2-window array
            win2.requestCloseWithSessionPrompt();
            auto *modal2 = win2.findChild<QWidget *>(QStringLiteral("sessionSaveModal"));
            QVERIFY(modal2 != nullptr);
            QVERIFY(modal2->isVisible());
            auto *skipBtn = modal2->findChild<QPushButton *>(QStringLiteral("sessionSaveSkipButton"));
            QVERIFY(skipBtn != nullptr);
            skipBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!win2.isVisible());
            const auto afterSkip = loadFromFile(sessionPath);
            QVERIFY(afterSkip.has_value());
            QCOMPARE(afterSkip->windows.size(), 2);
        }
    }

    [[maybe_unused]] static void testPaneHistoryCoreAndCrossPlatformBootstrap() {
        using namespace GhosttyUnionHistory;
        using namespace GhosttyUnionSession;

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString histDir = QDir(tmp.path()).filePath(QStringLiteral("hist-store"));
        const QByteArray prevHistEnv = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const bool hadHistEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
        qputenv("GHOSTTY_UNION_HISTORY_DIR", histDir.toUtf8());
        auto restoreHistEnv = qScopeGuard([&]() {
            if (hadHistEnv) {
                qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHistEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
            }
        });

        QCOMPARE(QDir::cleanPath(historyDirectory()), QDir::cleanPath(histDir));

        const QString id1 = generatePaneId();
        const QString id2 = generatePaneId();
        QVERIFY(id1 != id2);
        QVERIFY(isValidPaneId(id1));
        QVERIFY(isValidPaneId(QStringLiteral("0123456789abcdef-1234")));
        QVERIFY(!isValidPaneId(QString()));
        QVERIFY(!isValidPaneId(QStringLiteral("short")));
        QVERIFY(!isValidPaneId(QStringLiteral("../escape")));
        QVERIFY(!isValidPaneId(QStringLiteral("abc/12345678")));
        QVERIFY(!isValidPaneId(QStringLiteral("1234567890!abcdef")));
        QVERIFY(!isValidPaneId(QStringLiteral("--------")));

        const QString p1 = ensureHistoryFile(id1);
        QVERIFY(!p1.isEmpty());
        QVERIFY(QFileInfo::exists(p1));
#ifndef Q_OS_WIN
        const QFileDevice::Permissions perms = QFileInfo(p1).permissions();
        QVERIFY(perms.testFlag(QFileDevice::ReadOwner));
        QVERIFY(perms.testFlag(QFileDevice::WriteOwner));
        QVERIFY(!perms.testFlag(QFileDevice::ReadGroup));
        QVERIFY(!perms.testFlag(QFileDevice::ReadOther));
#endif
        {
            QFile f(p1);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QVERIFY(f.write("echo first\n") == 11);
        }
        // Re-ensuring an existing file must never truncate saved history
        QCOMPARE(ensureHistoryFile(id1), p1);
        {
            QFile f(p1);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), QByteArrayLiteral("echo first\n"));
        }

        // Removing pane history deletes both .history and .history.LOCK
        {
            QFile lockFile(p1 + QStringLiteral(".LOCK"));
            QVERIFY(lockFile.open(QIODevice::WriteOnly));
        }
        QVERIFY(removePaneHistory(id1));
        QVERIFY(!QFileInfo::exists(p1));
        QVERIFY(!QFileInfo::exists(p1 + QStringLiteral(".LOCK")));

        // Wrappers are idempotent and preserve Ghostty/bash semantics without duplication
        const QString zshDir = ensureZshWrapperDir();
        QVERIFY(!zshDir.isEmpty());
        QCOMPARE(ensureZshWrapperDir(), zshDir);
        const QString zshEnvPath = QDir(zshDir).filePath(QStringLiteral(".zshenv"));
        {
            QFile f(zshEnvPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray zData = f.readAll();
            QVERIFY(zData.contains("GHOSTTY_UNION_PANE_HISTFILE"));
            QVERIFY(zData.contains("fc' '-p'"));
            QVERIFY(zData.contains("SHARE_HISTORY"));
        }

        const QString bashRcPath = ensureBashRcFile();
        QVERIFY(!bashRcPath.isEmpty());
        QCOMPARE(ensureBashRcFile(), bashRcPath);
        {
            QFile f(bashRcPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray bData = f.readAll();
            QVERIFY(bData.contains("GHOSTTY_UNION_PANE_HISTFILE"));
            QVERIFY(bData.contains("PROMPT_COMMAND"));
            QVERIFY(!bData.contains("history -r"));
        }

        // Pruning respects keepIds, age threshold, and .shell-init directory
        const QString pKeep = ensureHistoryFile(id1);
        const QString pDrop = ensureHistoryFile(id2);
        QVERIFY(!pKeep.isEmpty() && !pDrop.isEmpty());
        QCOMPARE(pruneHistoryFiles({id1}, /*minAgeSeconds=*/3600), 0);
        QVERIFY(QFileInfo::exists(pDrop));
        QCOMPARE(pruneHistoryFiles({id1}, /*minAgeSeconds=*/0), 1);
        QVERIFY(QFileInfo::exists(pKeep));
        QVERIFY(!QFileInfo::exists(pDrop));
        QVERIFY(QFileInfo::exists(zshEnvPath));
        QVERIFY(QFileInfo::exists(bashRcPath));
        QCOMPARE(removeSpecificPaneHistories({id1, id2}, {id1}), 0);
        QCOMPARE(removeSpecificPaneHistories({id1}, {}), 1);
        QVERIFY(!QFileInfo::exists(pKeep));

        // Cross-platform PowerShell & cmd command-line builder checks
        QVERIFY(isPowerShellExecutable(QStringLiteral("pwsh")));
        QVERIFY(isPowerShellExecutable(QStringLiteral("pwsh.exe")));
        QVERIFY(isPowerShellExecutable(QStringLiteral("C:\\Program Files\\PowerShell\\7\\pwsh.exe")));
        QVERIFY(isPowerShellExecutable(QStringLiteral("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe")));
        QVERIFY(!isPowerShellExecutable(QStringLiteral("C:\\Windows\\System32\\cmd.exe")));
        QVERIFY(!isPowerShellExecutable(QStringLiteral("/bin/zsh")));

        const QString psCmd = buildWindowsShellCommandLine(
            QString(), QStringLiteral("C:/Program Files/PowerShell/7/pwsh.exe"), true);
        QVERIFY(psCmd.contains(QLatin1String("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\"")));
        QVERIFY(psCmd.contains(QLatin1String(" -NoExit -Command \"")));
        QVERIFY(psCmd.contains(QLatin1String("Set-PSReadLineOption -HistorySavePath $__gu_h -HistorySaveStyle SaveIncrementally")));

        QCOMPARE(
            buildWindowsShellCommandLine(QString(), QStringLiteral("C:/Windows/System32/cmd.exe"), true),
            QStringLiteral("\"C:\\Windows\\System32\\cmd.exe\""));
        QCOMPARE(
            buildWindowsShellCommandLine(QStringLiteral("pwsh.exe -NoLogo"), QStringLiteral("pwsh.exe"), true),
            QStringLiteral("pwsh.exe -NoLogo"));
        QCOMPARE(
            buildWindowsShellCommandLine(QString(), QStringLiteral("C:/pwsh.exe"), false),
            QStringLiteral("\"C:\\pwsh.exe\""));

        // SessionState paneId round-trip, validation, and cross-tab deduplication
        SessionState s;
        s.version = 1;
        const QString paneIdA = generatePaneId();
        const QString paneIdB = generatePaneId();
        SessionSplitNode leafA{SessionSplitNode::Type::Terminal, tmp.path(), true, Qt::Horizontal, {}, {}, paneIdA};
        SessionSplitNode leafB{SessionSplitNode::Type::Terminal, tmp.path(), false, Qt::Horizontal, {}, {}, paneIdB};
        SessionTabState t0;
        t0.root = SessionSplitNode{SessionSplitNode::Type::Split, QString(), false, Qt::Horizontal, {0.5, 0.5}, {leafA, leafB}, {}};
        SessionWindowState w0;
        w0.tabs = {t0};
        s.windows = {w0};

        const auto parsed = fromJson(toJson(s));
        QVERIFY(parsed.has_value());
        const QSet<QString> ids = collectPaneIds(*parsed);
        QCOMPARE(ids.size(), 2);
        QVERIFY(ids.contains(paneIdA));
        QVERIFY(ids.contains(paneIdB));

        // Duplicate paneId across tabs must be deduplicated cleanly
        QJsonObject dupJson = toJson(s);
        QJsonArray winArr = dupJson.value(QStringLiteral("windows")).toArray();
        QJsonObject winObj = winArr[0].toObject();
        QJsonArray tabsArr = winObj.value(QStringLiteral("tabs")).toArray();
        QJsonObject dupTab;
        dupTab.insert(QStringLiteral("splitTree"), QJsonObject{
            {QStringLiteral("type"), QStringLiteral("terminal")},
            {QStringLiteral("cwd"), tmp.path()},
            {QStringLiteral("paneId"), paneIdA},
        });
        tabsArr.append(dupTab);
        winObj.insert(QStringLiteral("tabs"), tabsArr);
        winArr[0] = winObj;
        dupJson.insert(QStringLiteral("windows"), winArr);
        const auto deduped = fromJson(dupJson);
        QVERIFY(deduped.has_value());
        QCOMPARE(deduped->windows[0].tabs[0].root.children[0].paneId, paneIdA);
        QVERIFY(deduped->windows[0].tabs[1].root.paneId.isEmpty());
    }

    [[maybe_unused]] static void testPerPaneIsolatedShellHistoryLiveAndSessionRestore() {
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        const QString histDir = QDir(rootTmp.path()).filePath(QStringLiteral("pane-history"));

        const QByteArray prevSess = qgetenv("GHOSTTY_UNION_SESSION_PATH");
        const bool hadSess = qEnvironmentVariableIsSet("GHOSTTY_UNION_SESSION_PATH");
        const QByteArray prevHist = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const bool hadHist = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
        const QByteArray prevShell = qgetenv("GHOSTTY_UNION_SHELL");
        const bool hadShell = qEnvironmentVariableIsSet("GHOSTTY_UNION_SHELL");

        qputenv("GHOSTTY_UNION_SESSION_PATH", sessionPath.toUtf8());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", histDir.toUtf8());

        auto restoreAllEnv = qScopeGuard([&]() {
            if (hadSess) qputenv("GHOSTTY_UNION_SESSION_PATH", prevSess); else qunsetenv("GHOSTTY_UNION_SESSION_PATH");
            if (hadHist) qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHist); else qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
            if (hadShell) qputenv("GHOSTTY_UNION_SHELL", prevShell); else qunsetenv("GHOSTTY_UNION_SHELL");
        });

#ifndef Q_OS_WIN
        const QString fakeHome = QDir(rootTmp.path()).filePath(QStringLiteral("home"));
        QVERIFY(QDir().mkpath(fakeHome));
        const QByteArray prevHome = qgetenv("HOME");
        const QByteArray prevZdot = qgetenv("ZDOTDIR");
        const bool hadZdot = qEnvironmentVariableIsSet("ZDOTDIR");
        qputenv("HOME", fakeHome.toUtf8());
        qputenv("ZDOTDIR", fakeHome.toUtf8());
        auto restoreHomeEnv = qScopeGuard([&]() {
            qputenv("HOME", prevHome);
            if (hadZdot) qputenv("ZDOTDIR", prevZdot); else qunsetenv("ZDOTDIR");
        });

        const QString globalZshHist = QDir(fakeHome).filePath(QStringLiteral(".zsh_history"));
        const QString globalBashHist = QDir(fakeHome).filePath(QStringLiteral(".bash_history"));
        {
            QFile zHist(globalZshHist);
            QVERIFY(zHist.open(QIODevice::WriteOnly));
            QVERIFY(zHist.write("echo __GLOBAL_ZSH_LEAK__\n") > 0);
            QFile zRc(QDir(fakeHome).filePath(QStringLiteral(".zshrc")));
            QVERIFY(zRc.open(QIODevice::WriteOnly));
            QVERIFY(zRc.write("HISTFILE=\"$HOME/.zsh_history\"\nHISTSIZE=5000\nSAVEHIST=5000\nsetopt SHARE_HISTORY\nPS1=\"ZTEST> \"\n") > 0);

            QFile bHist(globalBashHist);
            QVERIFY(bHist.open(QIODevice::WriteOnly));
            QVERIFY(bHist.write("echo __GLOBAL_BASH_LEAK__\n") > 0);
            QFile bRc(QDir(fakeHome).filePath(QStringLiteral(".bashrc")));
            QVERIFY(bRc.open(QIODevice::WriteOnly));
            QVERIFY(bRc.write("HISTFILE=\"$HOME/.bash_history\"\nHISTSIZE=5000\nPS1=\"BTEST> \"\n") > 0);
        }

        const QStringList candidateShells = {
            QStandardPaths::findExecutable(QStringLiteral("zsh")),
            QStandardPaths::findExecutable(QStringLiteral("bash")),
        };
        int shellsTested = 0;
        for (const QString &shellExe : candidateShells) {
            if (shellExe.isEmpty()) {
                continue;
            }
            ++shellsTested;
            const QString tag = QFileInfo(shellExe).fileName().toUpper();
            qputenv("GHOSTTY_UNION_SHELL", shellExe.toUtf8());
            QVERIFY(clearSessionFile(sessionPath));

            QString paneIdA;
            QString paneIdB;
            QString histPathA;
            QString histPathB;
            const QString cmdA = QStringLiteral("echo __ISO_A_%1__").arg(tag);
            const QString cmdB = QStringLiteral("echo __ISO_B_%1__").arg(tag);

            {
                MainWindow win1(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
                win1.resize(960, 620);
                win1.show();
                QVERIFY(QTest::qWaitForWindowExposed(&win1));
                win1.activateWindow();

                auto *tabs1 = win1.findChild<QTabWidget *>();
                QVERIFY(tabs1 != nullptr);
                auto *pane1 = qobject_cast<TerminalTabPane *>(tabs1->widget(0));
                QVERIFY(pane1 && pane1->activeTerminal());
                TerminalWidget *termA = pane1->activeTerminal();
                QTRY_VERIFY_WITH_TIMEOUT(termA->hasFocus(), 2000);
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(termA->historyFilePath()), 2000);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termA->plainTextSnapshot().contains(QLatin1Char('>')),
                    kLiveShellTimeoutMs);
                QTest::qWait(80);

                // Run a command only in Pane A
                QTest::keyClicks(termA, cmdA);
                QTest::keyClick(termA, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termA->plainTextSnapshot().contains(QStringLiteral("__ISO_A_%1__").arg(tag)),
                    kLiveShellTimeoutMs);
                QTRY_VERIFY2_WITH_TIMEOUT(
                    QFileInfo(termA->historyFilePath()).size() > 0,
                    qPrintable(QStringLiteral("shell=%1 histPath=%2 size=%3 snap=%4")
                                   .arg(shellExe,
                                        termA->historyFilePath(),
                                        QString::number(QFileInfo(termA->historyFilePath()).size()),
                                        termA->plainTextSnapshot())),
                    kLiveShellTimeoutMs);

                // Split into Pane B: Up-Arrow must NOT see Pane A or global history
                pane1->splitActive(Qt::Horizontal);
                TerminalWidget *termB = pane1->activeTerminal();
                QVERIFY(termB && termB != termA);
                QTRY_VERIFY_WITH_TIMEOUT(termB->hasFocus(), 2000);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termB->plainTextSnapshot().contains(QLatin1Char('>')),
                    kLiveShellTimeoutMs);
                QTest::qWait(80);

                QTest::keyClicks(termB, cmdB);
                QTest::keyClick(termB, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termB->plainTextSnapshot().contains(QStringLiteral("__ISO_B_%1__").arg(tag)),
                    kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(termB->historyFilePath()).size() > 0, kLiveShellTimeoutMs);
                QVERIFY(!termB->plainTextSnapshot().contains(QStringLiteral("__ISO_A_%1__").arg(tag)));
                QVERIFY(!termB->plainTextSnapshot().contains(QStringLiteral("__GLOBAL_")));

                // Open an unsaved split C, verify file exists, then close C -> its .history must be deleted
                pane1->splitActive(Qt::Vertical);
                TerminalWidget *termC = pane1->activeTerminal();
                QVERIFY(termC && termC != termA && termC != termB);
                const QString histPathC = termC->historyFilePath();
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(histPathC), 2000);
                QTest::keyClicks(termC, QStringLiteral("exit"));
                QTest::keyClick(termC, Qt::Key_Return);
                QTRY_COMPARE_WITH_TIMEOUT(pane1->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(histPathC), 2000);

                paneIdA = termA->paneId();
                paneIdB = termB->paneId();
                histPathA = termA->historyFilePath();
                histPathB = termB->historyFilePath();

                QVERIFY(win1.saveSessionLayout(false, QString()));
            }

            // After closing saved window, both pane history files remain intact
            QVERIFY(QFileInfo::exists(histPathA));
            QVERIFY(QFileInfo::exists(histPathB));

            const auto reloaded = loadFromFile(sessionPath);
            QVERIFY(reloaded.has_value());
            QCOMPARE(collectPaneIds(*reloaded), QSet<QString>({paneIdA, paneIdB}));

            MainWindow win2(reloaded->windows[0], nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win2.resize(960, 620);
            win2.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win2));
            win2.activateWindow();

            auto *tabs2 = win2.findChild<QTabWidget *>();
            QVERIFY(tabs2 != nullptr);
            auto *pane2 = qobject_cast<TerminalTabPane *>(tabs2->widget(0));
            QVERIFY(pane2 != nullptr);
            const QList<TerminalWidget *> restoredTerms = pane2->findChildren<TerminalWidget *>();
            QCOMPARE(restoredTerms.size(), 2);

            TerminalWidget *rA = nullptr;
            TerminalWidget *rB = nullptr;
            for (TerminalWidget *t : restoredTerms) {
                if (t->paneId() == paneIdA) rA = t;
                if (t->paneId() == paneIdB) rB = t;
            }
            QVERIFY(rA != nullptr && rB != nullptr);

            QTRY_VERIFY_WITH_TIMEOUT(rA->plainTextSnapshot().contains(QLatin1Char('>')), kLiveShellTimeoutMs);
            QTRY_VERIFY_WITH_TIMEOUT(rB->plainTextSnapshot().contains(QLatin1Char('>')), kLiveShellTimeoutMs);
            QTest::qWait(80);

            // Restored Pane A: pressing Up Arrow recalls cmdA and never cmdB or global history
            QTest::mouseClick(rA, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
            QTRY_VERIFY_WITH_TIMEOUT(rA->hasFocus(), 2000);
            QTest::keyClick(rA, Qt::Key_Up);
            QTRY_VERIFY_WITH_TIMEOUT(rA->plainTextSnapshot().contains(cmdA), kLiveShellTimeoutMs);
            QVERIFY(!rA->plainTextSnapshot().contains(cmdB));
            QVERIFY(!rA->plainTextSnapshot().contains(QStringLiteral("__GLOBAL_")));

            // Restored Pane B: pressing Up Arrow recalls cmdB and never cmdA or global history
            QTest::mouseClick(rB, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
            QTRY_VERIFY_WITH_TIMEOUT(rB->hasFocus(), 2000);
            QTest::keyClick(rB, Qt::Key_Up);
            QTRY_VERIFY_WITH_TIMEOUT(rB->plainTextSnapshot().contains(cmdB), kLiveShellTimeoutMs);
            QVERIFY(!rB->plainTextSnapshot().contains(cmdA));
            QVERIFY(!rB->plainTextSnapshot().contains(QStringLiteral("__GLOBAL_")));
            QTest::keyClick(rB, Qt::Key_Return);
            QTest::qWait(80);

            // Closing rB then re-saving layout prunes paneIdB's history file while keeping paneIdA
            QTest::keyClicks(rB, QStringLiteral("exit"));
            QTest::keyClick(rB, Qt::Key_Return);
            QTRY_COMPARE_WITH_TIMEOUT(pane2->findChildren<TerminalWidget *>().size(), 1, kLiveShellTimeoutMs);
            QVERIFY(win2.saveSessionLayout(false, QString()));
            QVERIFY(QFileInfo::exists(histPathA));
            QVERIFY(!QFileInfo::exists(histPathB));
        }
        QVERIFY(shellsTested >= 1);

        // Global shell histories must remain completely untouched
        {
            QFile zHist(globalZshHist);
            QVERIFY(zHist.open(QIODevice::ReadOnly));
            QCOMPARE(zHist.readAll(), QByteArrayLiteral("echo __GLOBAL_ZSH_LEAK__\n"));
            QFile bHist(globalBashHist);
            QVERIFY(bHist.open(QIODevice::ReadOnly));
            QCOMPARE(bHist.readAll(), QByteArrayLiteral("echo __GLOBAL_BASH_LEAK__\n"));
        }
#else
        // Windows: verify cmd.exe suppresses orphan .history files, while history-supported PowerShell
        // persists paneId histories across session save/restore and prunes removed splits.
        qputenv("GHOSTTY_UNION_SHELL", "cmd.exe");
        {
            MainWindow winCmd(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            winCmd.resize(900, 600);
            winCmd.show();
            QVERIFY(QTest::qWaitForWindowExposed(&winCmd));
            auto *paneCmd = qobject_cast<TerminalTabPane *>(winCmd.findChild<QTabWidget *>()->widget(0));
            TerminalWidget *cmdTerm = paneCmd ? paneCmd->activeTerminal() : nullptr;
            QVERIFY(cmdTerm != nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(cmdTerm->plainTextSnapshot().contains(QLatin1Char('>')), kLiveShellTimeoutMs);
            QVERIFY(!QFileInfo::exists(cmdTerm->historyFilePath()));
            QTest::keyClicks(cmdTerm, QStringLiteral("exit"));
            QTest::keyClick(cmdTerm, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(!winCmd.isVisible(), kLiveShellTimeoutMs);
        }

        auto canExecutePowerShell = [](const QString &exe) -> bool {
            if (exe.isEmpty()) {
                return false;
            }
            QProcess probe;
            probe.start(exe, {QStringLiteral("-NoLogo"), QStringLiteral("-NoProfile"),
                              QStringLiteral("-Command"), QStringLiteral("exit 0")});
            return probe.waitForStarted(3000) &&
                   probe.waitForFinished(5000) &&
                   probe.exitStatus() == QProcess::NormalExit &&
                   probe.exitCode() == 0;
        };
        QString psExe = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
        if (!canExecutePowerShell(psExe)) {
            psExe = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        }
        if (!psExe.isEmpty()) {
            qputenv("GHOSTTY_UNION_SHELL", psExe.toUtf8());
            QString paneIdA;
            QString paneIdB;
            QString histPathA;
            QString histPathB;
            {
                MainWindow win1(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
                win1.resize(900, 600);
                win1.show();
                QVERIFY(QTest::qWaitForWindowExposed(&win1));
                auto *tabs = win1.findChild<QTabWidget *>();
                auto *pane = qobject_cast<TerminalTabPane *>(tabs->widget(0));
                QVERIFY(pane && pane->activeTerminal());
                TerminalWidget *tA = pane->activeTerminal();
                QTRY_VERIFY_WITH_TIMEOUT(!tA->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
                pane->splitActive(Qt::Horizontal);
                TerminalWidget *tB = pane->activeTerminal();
                QVERIFY(tB && tB != tA);
                paneIdA = tA->paneId();
                paneIdB = tB->paneId();
                histPathA = tA->historyFilePath();
                histPathB = tB->historyFilePath();
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(histPathA) && QFileInfo::exists(histPathB), kLiveShellTimeoutMs);

                // Verify PSReadLine uses isolated per-pane HistorySavePath incrementally
                QTRY_VERIFY_WITH_TIMEOUT(!tB->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
                QTest::keyClicks(tB, QStringLiteral("$o = Get-PSReadLineOption; Write-Output ((Split-Path -Leaf $o.HistorySavePath) + '|' + $o.HistorySaveStyle)"));
                QTest::keyClick(tB, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(
                    tB->plainTextSnapshot().contains(QStringLiteral("%1.history|SaveIncrementally").arg(paneIdB)),
                    kLiveShellTimeoutMs);

                // Unsaved split C deleted on exit
                pane->splitActive(Qt::Vertical);
                TerminalWidget *tC = pane->activeTerminal();
                const QString histPathC = tC->historyFilePath();
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(histPathC), kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(!tC->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
                QTest::keyClicks(tC, QStringLiteral("exit"));
                QTest::keyClick(tC, Qt::Key_Return);
                QTRY_COMPARE_WITH_TIMEOUT(pane->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(histPathC), 3000);

                QVERIFY(win1.saveSessionLayout(false, QString()));
            }
            QVERIFY(QFileInfo::exists(histPathA) && QFileInfo::exists(histPathB));

            const auto loaded = loadFromFile(sessionPath);
            QVERIFY(loaded.has_value());
            QCOMPARE(collectPaneIds(*loaded), QSet<QString>({paneIdA, paneIdB}));

            MainWindow win2(loaded->windows[0], nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win2.resize(900, 600);
            win2.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win2));
            auto *pane2 = qobject_cast<TerminalTabPane *>(win2.findChild<QTabWidget *>()->widget(0));
            QCOMPARE(pane2->findChildren<TerminalWidget *>().size(), 2);
            TerminalWidget *rB = nullptr;
            for (TerminalWidget *t : pane2->findChildren<TerminalWidget *>()) {
                if (t->paneId() == paneIdB) rB = t;
            }
            QVERIFY(rB != nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(!rB->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
            QTest::mouseClick(rB, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
            QTest::keyClicks(rB, QStringLiteral("exit"));
            QTest::keyClick(rB, Qt::Key_Return);
            QTRY_COMPARE_WITH_TIMEOUT(pane2->findChildren<TerminalWidget *>().size(), 1, kLiveShellTimeoutMs);
            QVERIFY(win2.saveSessionLayout(false, QString()));
            QVERIFY(QFileInfo::exists(histPathA));
            QVERIFY(!QFileInfo::exists(histPathB));
        }
#endif
    }

    [[maybe_unused]] static void testUpdateCheckerAndPromptModal() {
        QCOMPARE(GhosttyUnionUpdate::currentVersion(), QStringLiteral(GHOSTTY_UNION_VERSION));

        QVERIFY(GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("v1.1.0")));
        QVERIFY(GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("1.2.3-rc.1")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("v1.0.0;rm -rf /")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("../main")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("-flag")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QString()));

        QVERIFY(GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.0.0"), QStringLiteral("v1.1.0")));
        QVERIFY(!GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.1.0"), QStringLiteral("v1.1.0")));
        QVERIFY(!GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.2.0"), QStringLiteral("v1.1.0")));
        QVERIFY(GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.1.0-rc1"), QStringLiteral("v1.1.0")));
        QVERIFY(!GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.1.0"), QStringLiteral("v1.1.0-rc1")));

        const auto validInfo = GhosttyUnionUpdate::parseGitHubLatestReleaseJson(QByteArray(
            "{\"tag_name\":\"v1.2.0\",\"name\":\"Ghostty Union v1.2.0\","
            "\"html_url\":\"https://github.com/AndrewK4758/ghostty-union/releases/tag/v1.2.0\","
            "\"draft\":false,\"prerelease\":false}"));
        QVERIFY(validInfo.valid);
        QCOMPARE(validInfo.tagName, QStringLiteral("v1.2.0"));
        QCOMPARE(validInfo.normalizedVersion, QStringLiteral("1.2.0"));
        QCOMPARE(validInfo.releaseName, QStringLiteral("Ghostty Union v1.2.0"));
        QCOMPARE(validInfo.htmlUrl, QStringLiteral("https://github.com/AndrewK4758/ghostty-union/releases/tag/v1.2.0"));

        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"v1.2.0\",\"draft\":true,\"prerelease\":false}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"v1.2.0\",\"draft\":false,\"prerelease\":true}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"../bad\",\"draft\":false,\"prerelease\":false}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"v1.2.0\",\"html_url\":\"http://example.com/release\"}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(QByteArray("{not-json")).valid);

        QTemporaryDir stateDir;
        QVERIFY(stateDir.isValid());
        const bool hadStateEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const QByteArray prevStateEnv = qgetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const auto restoreStateEnv = qScopeGuard([&]() {
            if (hadStateEnv) {
                qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH", prevStateEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
            }
        });
        const QString statePath = stateDir.filePath(QStringLiteral("update-state.json"));
        qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH", statePath.toUtf8());

        const qint64 nowSec = 1797000000;
        QVERIFY(GhosttyUnionUpdate::shouldAutoCheck(GhosttyUnionUpdate::UpdateState{}, nowSec));
        QVERIFY(!GhosttyUnionUpdate::shouldAutoCheck(
            GhosttyUnionUpdate::UpdateState{nowSec - 3600, QString()}, nowSec));
        QVERIFY(GhosttyUnionUpdate::shouldAutoCheck(
            GhosttyUnionUpdate::UpdateState{nowSec - 90000, QString()}, nowSec));

        GhosttyUnionUpdate::UpdateState st;
        st.lastCheckEpochSec = nowSec;
        st.skippedVersion = QStringLiteral("v1.0.5");
        QVERIFY(GhosttyUnionUpdate::saveUpdateState(st));
        const auto loadedSt = GhosttyUnionUpdate::loadUpdateState();
        QCOMPARE(loadedSt.lastCheckEpochSec, nowSec);
        QCOMPARE(loadedSt.skippedVersion, QStringLiteral("v1.0.5"));

#if defined(Q_OS_WIN)
        QCOMPARE(GhosttyUnionUpdate::inferInstallPrefix(QStringLiteral("C:/Apps/ghostty-union")),
                 QStringLiteral("C:/Apps/ghostty-union"));
        QVERIFY(!GhosttyUnionUpdate::resolveWindowsPowerShellExecutable().isEmpty());
#else
        QCOMPARE(GhosttyUnionUpdate::inferInstallPrefix(QStringLiteral("/home/ak/.local/bin")),
                 QStringLiteral("/home/ak/.local"));
#endif

        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(
                     QStringLiteral("C:/Users/Jane Doe/AppData/Local/Programs/ghostty-union/")),
                 QStringLiteral("C:\\Users\\Jane Doe\\AppData\\Local\\Programs\\ghostty-union"));
        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(QStringLiteral("C:/")),
                 QStringLiteral("C:\\"));
        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(QStringLiteral("//server/share/dir/")),
                 QStringLiteral("\\\\server\\share\\dir"));
        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(QStringLiteral("   ")), QString());

        const QStringList winArgs = GhosttyUnionUpdate::buildWindowsUpdaterArguments(
            QStringLiteral("C:/Users/ak/AppData/Local/Programs/ghostty-union/update.ps1"),
            QStringLiteral(" v1.2.1 "),
            QStringLiteral("C:/Users/ak/AppData/Local/Programs/ghostty-union/"),
            4242,
            /*pauseOnError=*/true);
        QCOMPARE(winArgs,
                 (QStringList{
                     QStringLiteral("-NoProfile"),
                     QStringLiteral("-ExecutionPolicy"),
                     QStringLiteral("Bypass"),
                     QStringLiteral("-File"),
                     QStringLiteral("C:\\Users\\ak\\AppData\\Local\\Programs\\ghostty-union\\update.ps1"),
                     QStringLiteral("-Yes"),
                     QStringLiteral("-Ref"),
                     QStringLiteral("v1.2.1"),
                     QStringLiteral("-InstallDir"),
                     QStringLiteral("C:\\Users\\ak\\AppData\\Local\\Programs\\ghostty-union"),
                     QStringLiteral("-WaitPid"),
                     QStringLiteral("4242"),
                     QStringLiteral("-Relaunch"),
                     QStringLiteral("-PauseOnError"),
                 }));
        const QStringList winArgsNoPause = GhosttyUnionUpdate::buildWindowsUpdaterArguments(
            QStringLiteral("C:/Apps/update.ps1"),
            QStringLiteral("v1.2.1"),
            QStringLiteral("C:/Apps"),
            99,
            /*pauseOnError=*/false);
        QVERIFY(!winArgsNoPause.contains(QStringLiteral("-PauseOnError")));

        QStringList probedOrder;
        const QString selectedPs = GhosttyUnionUpdate::selectWindowsPowerShellExecutable(
            {
                QString(),
                QStringLiteral("C:/Users/ak/AppData/Local/Microsoft/WindowsApps/pwsh.exe"),
                QStringLiteral("c:\\users\\ak\\appdata\\local\\microsoft\\windowsapps\\pwsh.exe"),
                QStringLiteral("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"),
            },
            [&probedOrder](const QString &candidate) {
                probedOrder.append(candidate);
                return candidate.endsWith(QStringLiteral("powershell.exe"), Qt::CaseInsensitive);
            });
        QCOMPARE(selectedPs,
                 QStringLiteral("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"));
        QCOMPARE(probedOrder.size(), 2);

        const QString noWorkingPs = GhosttyUnionUpdate::selectWindowsPowerShellExecutable(
            {QStringLiteral("C:\\Broken\\pwsh.exe")},
            [](const QString &) { return false; });
        QVERIFY(noWorkingPs.isEmpty());

        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        GhosttyUnionUpdate::ReleaseInfo promptInfo;
        promptInfo.tagName = QStringLiteral("v9.9.9");
        promptInfo.normalizedVersion = QStringLiteral("9.9.9");
        promptInfo.releaseName = QStringLiteral("Ghostty Union v9.9.9");
        promptInfo.htmlUrl = QStringLiteral("https://github.com/AndrewK4758/ghostty-union/releases/tag/v9.9.9");
        promptInfo.valid = true;

        win.showUpdatePrompt(promptInfo);
        QVERIFY(win.isUpdateModalVisible());
        auto *skipBtn = win.findChild<QPushButton *>(QStringLiteral("updateSkipButton"));
        QVERIFY(skipBtn != nullptr);
        QTest::mouseClick(skipBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
        QCOMPARE(GhosttyUnionUpdate::loadUpdateState().skippedVersion, QStringLiteral("v9.9.9"));

        win.showUpdatePrompt(promptInfo);
        QVERIFY(win.isUpdateModalVisible());
        auto *laterBtn = win.findChild<QPushButton *>(QStringLiteral("updateLaterButton"));
        QVERIFY(laterBtn != nullptr);
        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
        QCOMPARE(GhosttyUnionUpdate::loadUpdateState().skippedVersion, QStringLiteral("v9.9.9"));
    }

    [[maybe_unused]] static void testCliVersionFlag() {
#if defined(Q_OS_WIN)
        const QString exeName = QStringLiteral("ghostty-union.exe");
#else
        const QString exeName = QStringLiteral("ghostty-union");
#endif
        const QString binPath = QDir(QCoreApplication::applicationDirPath()).filePath(exeName);
        QVERIFY2(QFileInfo::exists(binPath), qPrintable(binPath));

        QProcess proc;
        proc.start(binPath, {QStringLiteral("--version")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(proc.exitCode(), 0);
        QCOMPARE(QString::fromUtf8(proc.readAllStandardOutput()).trimmed(),
                 QStringLiteral("ghostty-union " GHOSTTY_UNION_VERSION));
    }

    [[maybe_unused]] static void testEveryLaunchUpdateCheckAndContextMenus() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        QByteArray mockJson;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
            while (QTcpSocket *sock = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                auto replied = std::make_shared<bool>(false);
                QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, buf, replied, &mockJson]() {
                    buf->append(sock->readAll());
                    if (*replied || !buf->contains("\r\n\r\n")) {
                        return;
                    }
                    *replied = true;
                    const QByteArray hdr =
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/json\r\n"
                        "Connection: close\r\n"
                        "Content-Length: " +
                        QByteArray::number(mockJson.size()) + "\r\n\r\n";
                    sock->write(hdr + mockJson);
                    sock->flush();
                    sock->disconnectFromHost();
                });
                QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            }
        });

        QTemporaryDir stateDir;
        QVERIFY(stateDir.isValid());
        const bool hadStateEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const QByteArray prevStateEnv = qgetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const bool hadApiEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_UPDATE_API_URL");
        const QByteArray prevApiEnv = qgetenv("GHOSTTY_UNION_UPDATE_API_URL");
        const auto restoreEnvs = qScopeGuard([&]() {
            if (hadStateEnv) {
                qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH", prevStateEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
            }
            if (hadApiEnv) {
                qputenv("GHOSTTY_UNION_UPDATE_API_URL", prevApiEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_UPDATE_API_URL");
            }
        });

        qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH",
                stateDir.filePath(QStringLiteral("update-state.json")).toUtf8());
        qputenv("GHOSTTY_UNION_UPDATE_API_URL",
                QStringLiteral("http://127.0.0.1:%1/latest").arg(server.serverPort()).toUtf8());

        // Pre-seed a very recent check (5s ago) and a skipped version (v8.8.8)
        const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
        QVERIFY(GhosttyUnionUpdate::saveUpdateState(
            GhosttyUnionUpdate::UpdateState{nowSec - 5, QStringLiteral("v8.8.8")}));

        GhosttyUnionUpdate::UpdateCheckClient client;
        int availCount = 0;
        QString availTag;
        int upToDateCount = 0;
        QString upToDateTag;
        QObject::connect(&client, &GhosttyUnionUpdate::UpdateCheckClient::updateAvailable,
                         &client, [&](const GhosttyUnionUpdate::ReleaseInfo &info) {
                             ++availCount;
                             availTag = info.tagName;
                         });
        QObject::connect(&client, &GhosttyUnionUpdate::UpdateCheckClient::upToDate,
                         &client, [&](const QString &tag) {
                             ++upToDateCount;
                             upToDateTag = tag;
                         });

        // Every-launch mode (ignoreThrottle=true, ignoreSkipped=false) ignores 24h throttle
        // while honoring skippedVersion (v8.8.8)
        mockJson = QByteArray(
            "{\"tag_name\":\"v8.8.8\",\"name\":\"Ghostty Union v8.8.8\","
            "\"draft\":false,\"prerelease\":false}");
        client.checkForUpdate(/*ignoreThrottle=*/true, /*ignoreSkipped=*/false);
        QTRY_COMPARE_WITH_TIMEOUT(upToDateCount, 1, 3000);
        QCOMPARE(upToDateTag, QStringLiteral("v8.8.8"));
        QCOMPARE(availCount, 0);

        mockJson = QByteArray(
            "{\"tag_name\":\"v9.9.9\",\"name\":\"Ghostty Union v9.9.9\","
            "\"draft\":false,\"prerelease\":false}");
        client.checkForUpdate(/*ignoreThrottle=*/true, /*ignoreSkipped=*/false);
        QTRY_COMPARE_WITH_TIMEOUT(availCount, 1, 3000);
        QCOMPARE(availTag, QStringLiteral("v9.9.9"));

        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *tabBar = tabs->tabBar();
        QVERIFY(tabBar != nullptr);
        const QPoint tabCenter = tabBar->tabRect(0).center();
        QContextMenuEvent tabCtxEv(QContextMenuEvent::Mouse, tabCenter, tabBar->mapToGlobal(tabCenter));
        QCoreApplication::sendEvent(tabBar, &tabCtxEv);

        QMenu *tabMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr &&
                                     tabMenu->isVisible(),
                                 2000);
        auto *tabHelpMenu = tabMenu->findChild<QMenu *>(QStringLiteral("helpSubMenu"));
        QVERIFY(tabHelpMenu != nullptr);
        bool hasCheckInTabMenu = false;
        for (QAction *act : tabHelpMenu->actions()) {
            if (act->text().contains(QLatin1String("Check for Updates"))) {
                hasCheckInTabMenu = true;
                break;
            }
        }
        QVERIFY(hasCheckInTabMenu);
        tabMenu->close();

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        TerminalWidget *term0 = pane0->activeTerminal();
        QTest::mouseClick(term0, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));

        QMenu *termMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((termMenu = term0->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     termMenu->isVisible(),
                                 2000);
        auto *termHelpMenu = termMenu->findChild<QMenu *>(QStringLiteral("helpSubMenu"));
        QVERIFY(termHelpMenu != nullptr);
        QAction *termCheckAct = nullptr;
        for (QAction *act : termHelpMenu->actions()) {
            if (act->text().contains(QLatin1String("Check for Updates"))) {
                termCheckAct = act;
                break;
            }
        }
        QVERIFY(termCheckAct != nullptr);

        // Manual check from context menu overrides skippedVersion (v8.8.8) and shows Update Available
        mockJson = QByteArray(
            "{\"tag_name\":\"v8.8.8\",\"name\":\"Ghostty Union v8.8.8\","
            "\"draft\":false,\"prerelease\":false}");
        termMenu->close();
        termCheckAct->trigger();

        auto *titleLabel = win.findChild<QLabel *>(QStringLiteral("updatePromptTitle"));
        auto *summaryLabel = win.findChild<QLabel *>(QStringLiteral("updatePromptSummaryText"));
        auto *laterBtn = win.findChild<QPushButton *>(QStringLiteral("updateLaterButton"));
        auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("updateConfirmButton"));
        QVERIFY(titleLabel && summaryLabel && laterBtn && confirmBtn);

        QTRY_VERIFY_WITH_TIMEOUT(win.isUpdateModalVisible(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(titleLabel->text(), QStringLiteral("Update Available"), 3000);
        QVERIFY(summaryLabel->text().contains(QLatin1String("v8.8.8")));

        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());

        // Manual check when up to date shows "Up to Date" and OK dismisses cleanly
        mockJson = QStringLiteral(
                       "{\"tag_name\":\"v%1\",\"name\":\"Ghostty Union v%1\","
                       "\"draft\":false,\"prerelease\":false}")
                       .arg(QStringLiteral(GHOSTTY_UNION_VERSION))
                       .toUtf8();
        win.checkForUpdatesNow();
        QVERIFY(win.isUpdateModalVisible());
        QTRY_COMPARE_WITH_TIMEOUT(titleLabel->text(), QStringLiteral("Up to Date"), 3000);
        QVERIFY(confirmBtn->isVisible());
        QCOMPARE(confirmBtn->text(), QStringLiteral("OK"));
        QTest::mouseClick(confirmBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());

        // Network error during manual check shows "Update Check Failed" and Close dismisses cleanly
        server.close();
        win.checkForUpdatesNow();
        QVERIFY(win.isUpdateModalVisible());
        QTRY_COMPARE_WITH_TIMEOUT(titleLabel->text(), QStringLiteral("Update Check Failed"), 10000);
        QVERIFY(laterBtn->isVisible());
        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
    }

    [[maybe_unused]] static void testShellProfileDiscoveryAndConfig() {
        using namespace GhosttyUnionShell;

        // Windows Lxss record filtering: state==1 kept, default first, transitional state==3 & docker-desktop* excluded
        const QList<LxssDistroRecord> lxss{
            {QStringLiteral("Ubuntu"), false, 1},
            {QStringLiteral("Debian"), true, 1},
            {QStringLiteral("ArchOld"), false, 3},
            {QStringLiteral("docker-desktop"), false, 1},
            {QStringLiteral("docker-desktop-data"), false, 1},
            {QStringLiteral("-invalid"), false, 1},
        };
        const QList<ShellProfile> wslProfiles = parseLxssDistros(lxss);
        QCOMPARE(wslProfiles.size(), 2);
        QCOMPARE(wslProfiles[0].id, QStringLiteral("wsl:Debian"));
        QCOMPARE(wslProfiles[0].displayName, QStringLiteral("Debian (WSL)"));
        QCOMPARE(wslProfiles[0].kind, ShellKind::WindowsWsl);
        QCOMPARE(wslProfiles[1].id, QStringLiteral("wsl:Ubuntu"));

        // UTF-16LE (BOM and BOM-less) and UTF-8 wsl.exe --list --quiet decoding
        auto makeUtf16Le = [](const QString &text, bool withBom) {
            QByteArray out;
            if (withBom) {
                out.append('\xFF');
                out.append('\xFE');
            }
            for (const QChar ch : text) {
                const ushort u = ch.unicode();
                out.append(static_cast<char>(u & 0xFF));
                out.append(static_cast<char>((u >> 8) & 0xFF));
            }
            return out;
        };
        const QString wslListText = QStringLiteral("Ubuntu\r\nDebian\r\ndocker-desktop\r\n\r\n");
        const auto parsedBom = parseWslListQuietOutput(makeUtf16Le(wslListText, true));
        const auto parsedNoBom = parseWslListQuietOutput(makeUtf16Le(wslListText, false));
        const auto parsedUtf8 = parseWslListQuietOutput(wslListText.toUtf8());
        QCOMPARE(parsedBom.size(), 2);
        QCOMPARE(parsedNoBom.size(), 2);
        QCOMPARE(parsedUtf8.size(), 2);
        QCOMPARE(parsedNoBom[0].wslDistro, QStringLiteral("Debian"));
        QCOMPARE(parsedNoBom[1].wslDistro, QStringLiteral("Ubuntu"));

        // Localized error text from uninitialized WSL must not become a distro entry
        const auto parsedErr = parseWslListQuietOutput(
            makeUtf16Le(QStringLiteral("Windows Subsystem for Linux has no installed distributions.\r\n"), false));
        QVERIFY(parsedErr.isEmpty());

        // POSIX discovery deduplicates canonical/symlinked shell paths and always returns >=1 profile
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        ShellDiscoveryContext posixCtx;
        posixCtx.targetOs = TargetOs::Linux;
        posixCtx.profilesConfigPath = QDir(tmpDir.path()).filePath(QStringLiteral("absent.json"));
        posixCtx.skipSettingsRead = true;
        posixCtx.posixEnvShellOverride = QStringLiteral("/usr/bin/zsh");
        posixCtx.posixShellCandidatesOverride = QStringList{
            QStringLiteral("/bin/zsh"),
            QStringLiteral("/usr/bin/zsh"),
            QStringLiteral("/usr/bin/bash"),
            QStringLiteral("/usr/bin/pwsh"),
        };
        const ShellCatalog posixCat = discoverProfiles(posixCtx);
        QVERIFY(posixCat.visibleProfiles.size() >= 3);
        int zshCount = 0;
        for (const ShellProfile &p : posixCat.allProfiles) {
            if (p.id == QLatin1String("zsh")) ++zshCount;
        }
        QCOMPARE(zshCount, 1);

        // Unquoted existing path with spaces (e.g. "Program Files" style) is kept intact as program
        const QString spacedDir = QDir(tmpDir.path()).filePath(QStringLiteral("Program Files"));
        QVERIFY(QDir().mkpath(spacedDir));
        const QString spacedBin = QDir(spacedDir).filePath(QStringLiteral("pwsh.exe"));
        {
            QFile f(spacedBin);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("stub");
        }
        const ShellProfile spacedProf = profileFromCommandOverride(spacedBin, TargetOs::Windows);
        QCOMPARE(spacedProf.program, spacedBin);
        QVERIFY(spacedProf.args.isEmpty());
        QCOMPARE(spacedProf.kind, ShellKind::PowerShell);

        // profiles.json merge: custom profile + partial built-in override (hidden=true omitting program) + defaultProfile
        const QString validCfgPath = QDir(tmpDir.path()).filePath(QStringLiteral("profiles.json"));
        {
            QFile f(validCfgPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({
                "version": 1,
                "defaultProfile": "custom-pwsh",
                "profiles": [
                    { "id": "bash", "hidden": true },
                    {
                        "id": "custom-pwsh",
                        "name": "PowerShell Custom",
                        "program": "/usr/local/bin/pwsh",
                        "args": ["-NoLogo"],
                        "env": { "MY_CUSTOM_VAR": "1" },
                        "startingDirectory": "/tmp"
                    }
                ]
            })");
        }
        posixCtx.profilesConfigPath = validCfgPath;
        const ShellCatalog mergedCat = discoverProfiles(posixCtx);
        QVERIFY(mergedCat.diagnostics.isEmpty());
        QCOMPARE(mergedCat.defaultProfileId, QStringLiteral("custom-pwsh"));
        const auto customProf = findProfileByIdOrName(mergedCat.allProfiles, QStringLiteral("custom-pwsh"));
        QVERIFY(customProf.has_value());
        QCOMPARE(customProf->args, QStringList{QStringLiteral("-NoLogo")});
        QCOMPARE(customProf->env.value(QStringLiteral("MY_CUSTOM_VAR")), QStringLiteral("1"));
        QCOMPARE(customProf->startingDirectory, QStringLiteral("/tmp"));
        bool bashVisible = false;
        for (const ShellProfile &p : mergedCat.visibleProfiles) {
            if (p.id == QLatin1String("bash")) bashVisible = true;
        }
        QVERIFY(!bashVisible);
        const ShellProfile resolvedDef = resolveDefaultProfile(mergedCat, std::optional<QString>(QString()), TargetOs::Linux);
        QCOMPARE(resolvedDef.id, QStringLiteral("custom-pwsh"));

        // Corrupt JSON & invalid entry degrade safely with boundary diagnostic
        const QString badCfgPath = QDir(tmpDir.path()).filePath(QStringLiteral("bad-profiles.json"));
        {
            QFile f(badCfgPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("{ broken json");
        }
        posixCtx.profilesConfigPath = badCfgPath;
        const ShellCatalog badCat = discoverProfiles(posixCtx);
        QVERIFY(!badCat.visibleProfiles.isEmpty());
        QVERIFY(!badCat.diagnostics.isEmpty());
        QVERIFY(badCat.diagnostics.first().contains(QLatin1String("shell.profiles.config_invalid")));

        // Partial invalid entry skipped while valid custom entry kept
        const QString partialBadPath = QDir(tmpDir.path()).filePath(QStringLiteral("partial-bad.json"));
        {
            QFile f(partialBadPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({
                "version": 1,
                "profiles": [
                    { "id": "bad-entry", "program": "" },
                    { "id": "good-entry", "name": "Good", "program": "/bin/sh" }
                ]
            })");
        }
        posixCtx.profilesConfigPath = partialBadPath;
        const ShellCatalog partialCat = discoverProfiles(posixCtx);
        QVERIFY(findProfileByIdOrName(partialCat.allProfiles, QStringLiteral("good-entry")).has_value());
        QVERIFY(!findProfileByIdOrName(partialCat.allProfiles, QStringLiteral("bad-entry")).has_value());
        QVERIFY(!partialCat.diagnostics.isEmpty());
    }

    [[maybe_unused]] static void testShellLauncherQuotingHistoryAndCwd() {
        using namespace GhosttyUnionShell;

        // Win32 CommandLineToArgvW quoting edge cases
        QCOMPARE(quoteWin32Arg(QString()), QStringLiteral("\"\""));
        QCOMPARE(quoteWin32Arg(QStringLiteral("plain")), QStringLiteral("plain"));
        QCOMPARE(quoteWin32Arg(QStringLiteral("C:\\Program Files\\PowerShell\\7\\pwsh.exe")),
                 QStringLiteral("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\""));
        QCOMPARE(quoteWin32Arg(QStringLiteral("C:\\My Dir\\")),
                 QStringLiteral("\"C:\\My Dir\\\\\""));
        QCOMPARE(quoteWin32Arg(QStringLiteral("say \"hi\"")),
                 QStringLiteral("\"say \\\"hi\\\"\""));

        // Windows PowerShell 7 with spaces + pane history vs conflicting user -Command/-File args
        ShellProfile winPwsh;
        winPwsh.id = QStringLiteral("pwsh");
        winPwsh.displayName = QStringLiteral("PowerShell 7");
        winPwsh.program = QStringLiteral("C:/Program Files/PowerShell/7/pwsh.exe");
        winPwsh.kind = ShellKind::PowerShell;
        winPwsh.env.insert(QStringLiteral("USER_VAR"), QStringLiteral("keep"));
        winPwsh.env.insert(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"), QStringLiteral("spoofed"));
        winPwsh.env.insert(QStringLiteral("ghostty_union_pane_histfile"), QStringLiteral("lowercase_spoofed"));

        ShellLaunchRequest winPsReq;
        winPsReq.profile = winPwsh;
        winPsReq.workingDirectory = QStringLiteral("C:\\Users\\dev");
        winPsReq.targetOs = TargetOs::Windows;
        winPsReq.enablePaneHistory = true;
        winPsReq.paneHistoryPath = QStringLiteral("C:/Users/dev/pane.history");
        const ShellLaunchPlan winPsPlan = compileLaunchPlan(winPsReq);
        QVERIFY(winPsPlan.valid);
        QCOMPARE(winPsPlan.historyMode, HistoryMode::PowerShellPsReadLine);
        const QString winPsPrefix = QStringLiteral("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\" -NoExit -EncodedCommand ");
        QVERIFY(winPsPlan.win32CommandLine.startsWith(winPsPrefix));
        const QByteArray psRaw = QByteArray::fromBase64(winPsPlan.win32CommandLine.mid(winPsPrefix.size()).toLatin1());
        QVERIFY(!psRaw.isEmpty() && (psRaw.size() % 2 == 0));
        QString psDecoded;
        for (qsizetype i = 0; i < psRaw.size(); i += 2) {
            psDecoded.append(QChar(static_cast<char16_t>(static_cast<unsigned char>(psRaw[i]) |
                                                         (static_cast<unsigned char>(psRaw[i + 1]) << 8))));
        }
        QVERIFY(psDecoded.contains(QLatin1String("HistorySavePath")) && psDecoded.contains(QLatin1String("PSConsoleHostReadLine")));
        QCOMPARE(winPsPlan.envSet.value(QStringLiteral("USER_VAR")), QStringLiteral("keep"));
        QCOMPARE(winPsPlan.envSet.value(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE")),
                 QStringLiteral("C:\\Users\\dev\\pane.history"));
        QVERIFY(!winPsPlan.envSet.contains(QStringLiteral("ghostty_union_pane_histfile")));

        // Conflicting PowerShell -File suppresses -Command history injection and strips spoofed histfile from envSet
        winPsReq.profile.args = QStringList{QStringLiteral("-File"), QStringLiteral("init.ps1")};
        const ShellLaunchPlan winPsFilePlan = compileLaunchPlan(winPsReq);
        QCOMPARE(winPsFilePlan.historyMode, HistoryMode::None);
        QVERIFY(!winPsFilePlan.win32CommandLine.contains(QLatin1String("-NoExit")));
        QVERIFY(!winPsFilePlan.envSet.contains(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE")));
        QVERIFY(!winPsFilePlan.envSet.contains(QStringLiteral("ghostty_union_pane_histfile")));
        QVERIFY(winPsFilePlan.envUnset.contains(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE")));

        // POSIX Zsh unset keys (GHOSTTY_UNION_GHOSTTY_ZSHENV, LINES, COLUMNS) are stripped from envSet
        ShellProfile zshEnvProf;
        zshEnvProf.id = QStringLiteral("zsh");
        zshEnvProf.program = QStringLiteral("/usr/bin/zsh");
        zshEnvProf.kind = ShellKind::PosixZsh;
        zshEnvProf.env.insert(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"), QStringLiteral("/tmp/evil.zsh"));
        zshEnvProf.env.insert(QStringLiteral("LINES"), QStringLiteral("9"));
        zshEnvProf.env.insert(QStringLiteral("COLUMNS"), QStringLiteral("42"));
        ShellLaunchRequest zshEnvReq;
        zshEnvReq.profile = zshEnvProf;
        zshEnvReq.targetOs = TargetOs::Linux;
        zshEnvReq.enablePaneHistory = true;
        zshEnvReq.paneHistoryPath = QStringLiteral("/tmp/z.history");
        zshEnvReq.zshWrapperDir = QStringLiteral("/tmp/zwrap");
        const ShellLaunchPlan zshEnvPlan = compileLaunchPlan(zshEnvReq);
        QVERIFY(!zshEnvPlan.envSet.contains(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV")));
        QVERIFY(zshEnvPlan.envUnset.contains(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV")));
        QVERIFY(!zshEnvPlan.envSet.contains(QStringLiteral("LINES")));
        QVERIFY(zshEnvPlan.envUnset.contains(QStringLiteral("LINES")));
        QVERIFY(!zshEnvPlan.envSet.contains(QStringLiteral("COLUMNS")));
        QVERIFY(zshEnvPlan.envUnset.contains(QStringLiteral("COLUMNS")));

        // Windows WSL launch: guest Linux path + empty CWD -> explicit --cd ~ and zero history
        ShellProfile wslProf;
        wslProf.id = QStringLiteral("wsl:Ubuntu-24.04");
        wslProf.displayName = QStringLiteral("Ubuntu-24.04 (WSL)");
        wslProf.program = QStringLiteral("wsl.exe");
        wslProf.wslDistro = QStringLiteral("Ubuntu-24.04");
        wslProf.kind = ShellKind::WindowsWsl;

        ShellLaunchRequest wslReq;
        wslReq.profile = wslProf;
        wslReq.workingDirectory = QStringLiteral("/home/dev/my project");
        wslReq.targetOs = TargetOs::Windows;
        wslReq.enablePaneHistory = true;
        wslReq.paneHistoryPath = QStringLiteral("C:/Users/dev/pane.history");
        const ShellLaunchPlan wslPlan = compileLaunchPlan(wslReq);
        QVERIFY(wslPlan.valid);
        QCOMPARE(wslPlan.historyMode, HistoryMode::None);
        QVERIFY(wslPlan.diagnosticMessage.contains(QLatin1String("shell.history.skipped_unsupported")));
        QCOMPARE(wslPlan.win32CommandLine,
                 QStringLiteral("wsl.exe -d Ubuntu-24.04 --cd \"/home/dev/my project\""));
        QVERIFY(wslPlan.win32CurrentDirectory.isEmpty());

        wslReq.workingDirectory.clear();
        const ShellLaunchPlan wslHomePlan = compileLaunchPlan(wslReq);
        QCOMPARE(wslHomePlan.win32CommandLine, QStringLiteral("wsl.exe -d Ubuntu-24.04 --cd ~"));
        QVERIFY(wslHomePlan.win32CurrentDirectory.isEmpty());

        // Default-distro wsl.exe (empty wslDistro) is valid, emits wsl.exe --cd ~, and is not hijacked by built-in distros
        const ShellProfile defaultWsl = profileFromCommandOverride(QStringLiteral("wsl.exe"), TargetOs::Windows);
        QVERIFY(defaultWsl.isValid());
        QVERIFY(defaultWsl.wslDistro.isEmpty());
        ShellLaunchRequest defWslReq;
        defWslReq.profile = defaultWsl;
        defWslReq.targetOs = TargetOs::Windows;
        defWslReq.enablePaneHistory = true;
        const ShellLaunchPlan defWslPlan = compileLaunchPlan(defWslReq);
        QVERIFY(defWslPlan.valid);
        QCOMPARE(defWslPlan.win32CommandLine, QStringLiteral("wsl.exe --cd ~"));

        ShellCatalog wslEnvCat;
        wslEnvCat.allProfiles = {wslProf};
        wslEnvCat.visibleProfiles = {wslProf};
        const ShellProfile envDefaultWsl = resolveDefaultProfile(
            wslEnvCat, QStringLiteral("wsl.exe"), TargetOs::Windows);
        QCOMPARE(envDefaultWsl.id, QStringLiteral("adhoc:wsl"));
        QVERIFY(envDefaultWsl.wslDistro.isEmpty());

        // WSL -d extraction stops at -- / -e / --exec so guest command flags are preserved
        const ShellProfile wslTmux = profileFromCommandOverride(
            QStringLiteral("wsl.exe -- tmux new-session -d work"), TargetOs::Windows);
        QVERIFY(wslTmux.isValid());
        QVERIFY(wslTmux.wslDistro.isEmpty());
        QCOMPARE(wslTmux.args, QStringList({QStringLiteral("--"), QStringLiteral("tmux"),
                                            QStringLiteral("new-session"), QStringLiteral("-d"), QStringLiteral("work")}));
        const ShellProfile wslLs = profileFromCommandOverride(
            QStringLiteral("wsl.exe -- ls -d /tmp"), TargetOs::Windows);
        QVERIFY(wslLs.isValid());
        QVERIFY(wslLs.wslDistro.isEmpty());

        // Ad-hoc wsl.exe with extra args uses adhoc:wsl:<distro> and round-trips through restore
        const ShellProfile adhocWsl = profileFromCommandOverride(
            QStringLiteral("wsl.exe -d Ubuntu -u root"), TargetOs::Windows);
        QVERIFY(adhocWsl.isValid());
        QCOMPARE(adhocWsl.id, QStringLiteral("adhoc:wsl:Ubuntu"));
        QCOMPARE(adhocWsl.wslDistro, QStringLiteral("Ubuntu"));
        QCOMPARE(adhocWsl.args, QStringList({QStringLiteral("-u"), QStringLiteral("root")}));
        ShellCatalog emptyWinCat;
        const RestoreProfileResult adhocWslRestored = resolveProfileForRestore(
            adhocWsl.id, adhocWsl.program,
            QStringList{QStringLiteral("-d"), QStringLiteral("Ubuntu"), QStringLiteral("-u"), QStringLiteral("root")},
            emptyWinCat, std::nullopt, TargetOs::Windows);
        QVERIFY(!adhocWslRestored.usedFallback);
        QCOMPARE(adhocWslRestored.profile.wslDistro, QStringLiteral("Ubuntu"));
        QCOMPARE(adhocWslRestored.profile.args, QStringList({QStringLiteral("-u"), QStringLiteral("root")}));

        // Invalid or dangling WSL -d args in ad-hoc restore fail closed to fallback
        QVERIFY(resolveProfileForRestore(QStringLiteral("adhoc:wsl"), QStringLiteral("wsl.exe"),
                                         QStringList{QStringLiteral("-d"), QStringLiteral("docker-desktop")},
                                         emptyWinCat, std::nullopt, TargetOs::Windows)
                    .usedFallback);
        QVERIFY(resolveProfileForRestore(QStringLiteral("adhoc:wsl"), QStringLiteral("wsl.exe"),
                                         QStringList{QStringLiteral("-d"), QStringLiteral("-evil")},
                                         emptyWinCat, std::nullopt, TargetOs::Windows)
                    .usedFallback);
        QVERIFY(resolveProfileForRestore(QStringLiteral("adhoc:wsl"), QStringLiteral("wsl.exe"),
                                         QStringList{QStringLiteral("-d")},
                                         emptyWinCat, std::nullopt, TargetOs::Windows)
                    .usedFallback);

        // profiles.json WSL entries using args: ["-d", "Ubuntu", "-u", "root"] and default wsl.exe are accepted
        {
            QTemporaryDir wslCfgTmp;
            QVERIFY(wslCfgTmp.isValid());
            const QString wslCfgPath = QDir(wslCfgTmp.path()).filePath(QStringLiteral("profiles.json"));
            QFile wf(wslCfgPath);
            QVERIFY(wf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            wf.write(R"({"version":1,"profiles":[
                {"id":"ubuntu-root","name":"Ubuntu Root","program":"wsl.exe","args":["-d","Ubuntu","-u","root"]},
                {"id":"wsl-default","name":"Default WSL","program":"wsl.exe"}
            ]})");
            wf.close();
            const ProfilesMergeResult wslCfgRes = mergeUserProfilesFile({}, wslCfgPath);
            QVERIFY(wslCfgRes.diagnostics.isEmpty());
            const auto uRoot = findProfileByIdOrName(wslCfgRes.mergedProfiles, QStringLiteral("ubuntu-root"));
            const auto wDef = findProfileByIdOrName(wslCfgRes.mergedProfiles, QStringLiteral("wsl-default"));
            QVERIFY(uRoot.has_value() && wDef.has_value());
            QCOMPARE(uRoot->wslDistro, QStringLiteral("Ubuntu"));
            QCOMPARE(uRoot->args, QStringList({QStringLiteral("-u"), QStringLiteral("root")}));
            QVERIFY(wDef->wslDistro.isEmpty());
        }

        // Invalid flag-like WSL distro rejected fail-closed
        ShellProfile badWsl = wslProf;
        badWsl.wslDistro = QStringLiteral("-evil");
        wslReq.profile = badWsl;
        QVERIFY(!compileLaunchPlan(wslReq).valid);

        // WindowsCmd and POSIX /bin/sh suppress history
        ShellProfile cmdProf;
        cmdProf.id = QStringLiteral("cmd");
        cmdProf.program = QStringLiteral("cmd.exe");
        cmdProf.kind = ShellKind::WindowsCmd;
        ShellLaunchRequest cmdReq;
        cmdReq.profile = cmdProf;
        cmdReq.targetOs = TargetOs::Windows;
        cmdReq.enablePaneHistory = true;
        cmdReq.paneHistoryPath = QStringLiteral("C:/pane.history");
        const ShellLaunchPlan cmdPlan = compileLaunchPlan(cmdReq);
        QCOMPARE(cmdPlan.historyMode, HistoryMode::None);
        QVERIFY(cmdPlan.diagnosticMessage.contains(QLatin1String("shell.history.skipped_unsupported")));

        // Conflicting Bash --norc / -c and POSIX pwsh -EncodedCommand suppress history injection
        ShellProfile bashProf;
        bashProf.id = QStringLiteral("bash");
        bashProf.program = QStringLiteral("/bin/bash");
        bashProf.args = QStringList{QStringLiteral("--norc")};
        bashProf.kind = ShellKind::PosixBash;
        ShellLaunchRequest bashReq;
        bashReq.profile = bashProf;
        bashReq.targetOs = TargetOs::Linux;
        bashReq.enablePaneHistory = true;
        bashReq.paneHistoryPath = QStringLiteral("/tmp/p.history");
        bashReq.bashRcPath = QStringLiteral("/tmp/bashrc");
        const ShellLaunchPlan bashPlan = compileLaunchPlan(bashReq);
        QCOMPARE(bashPlan.historyMode, HistoryMode::None);
        QVERIFY(!bashPlan.posixArgv.contains(QStringLiteral("--rcfile")));

        ShellProfile linuxPwsh;
        linuxPwsh.id = QStringLiteral("pwsh");
        linuxPwsh.program = QStringLiteral("/usr/bin/pwsh");
        linuxPwsh.args = QStringList{QStringLiteral("-EncodedCommand"), QStringLiteral("QQ==")};
        linuxPwsh.kind = ShellKind::PowerShell;
        ShellLaunchRequest linuxPwshReq;
        linuxPwshReq.profile = linuxPwsh;
        linuxPwshReq.targetOs = TargetOs::Linux;
        linuxPwshReq.enablePaneHistory = true;
        linuxPwshReq.paneHistoryPath = QStringLiteral("/tmp/p.history");
        const ShellLaunchPlan linuxPwshPlan = compileLaunchPlan(linuxPwshReq);
        QCOMPARE(linuxPwshPlan.historyMode, HistoryMode::None);
        QCOMPARE(linuxPwshPlan.cwdPolicy, CwdPolicy::Osc7Preferred);

        // POSIX PowerShell CwdPolicy::Osc7Preferred preserves OSC 7 over stale /proc CWD
        QCOMPARE(resolveLiveCwd(CwdPolicy::Osc7Preferred, QStringLiteral("/tmp/target"), true, QStringLiteral("/tmp/start")),
                 QStringLiteral("/tmp/target"));
        QCOMPARE(resolveLiveCwd(CwdPolicy::Osc7Preferred, QStringLiteral("/tmp/start"), false, QStringLiteral("/tmp/proc")),
                 QStringLiteral("/tmp/proc"));

        // Windows WSL OSC 7 custom hostname accepted; post-decode control chars and UNC shares rejected
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://custom-wsl-host/home/dev/repo"),
                     QStringLiteral("WIN-PC"),
                     /*allowAnyHost=*/true),
                 QStringLiteral("/home/dev/repo"));
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("file://custom-wsl-host/home/dev%0Aevil"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("file://anyhost/%2f%2fattacker.com%2fshare"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("file://anyhost/%5cattacker.com%5cshare"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("kitty-shell-cwd://anyhost//attacker.com/share"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("//attacker.com/share"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/false)
                    .isEmpty());
        QVERIFY(!isValidWslGuestPath(QStringLiteral("//attacker.com/share")));
        QCOMPARE(resolveRestoredCwd(winPwsh, QStringLiteral("//attacker.com/share"),
                                    TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("C:\\Users\\ak"));

        // WSL restore & cross-namespace resolveInitialCwd sanitization + startingDirectory precedence
        QCOMPARE(resolveRestoredCwd(wslProf, QStringLiteral("/home/dev/repo"), TargetOs::Windows),
                 QStringLiteral("/home/dev/repo"));
        QCOMPARE(resolveRestoredCwd(wslProf, QStringLiteral("~"), TargetOs::Windows),
                 QStringLiteral("~"));
        QCOMPARE(resolveRestoredCwd(wslProf, QStringLiteral("~foo"), TargetOs::Windows),
                 QStringLiteral("~"));
        QCOMPARE(resolveRestoredCwd(wslProf, QString(), TargetOs::Windows),
                 QStringLiteral("~"));

        // Fresh WSL tab opened from native Windows PowerShell defaults to ~
        QCOMPARE(resolveInitialCwd(wslProf, QString(), QStringLiteral("C:\\Users\\ak\\proj"),
                                   ShellKind::PowerShell, TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("~"));
        // Splitting/duplicating an existing WSL pane inherits its WSL Linux CWD
        QCOMPARE(resolveInitialCwd(wslProf, QString(), QStringLiteral("/home/ak/work"),
                                   ShellKind::WindowsWsl, TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("/home/ak/work"));
        // Opening native PowerShell from a focused WSL pane sanitizes POSIX path to Windows home
        QCOMPARE(resolveInitialCwd(winPwsh, QString(), QStringLiteral("/home/ak/work"),
                                   ShellKind::WindowsWsl, TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("C:\\Users\\ak"));
        // startingDirectory applies when explicitCwd is empty, and explicitCwd overrides startingDirectory
        // Use real OS-built temporary directories so the test passes identically on Linux, macOS, and Windows.
        QTemporaryDir cwdTmp;
        QVERIFY(cwdTmp.isValid());
        const QString startDir = QDir(cwdTmp.path()).filePath(QStringLiteral("projects"));
        const QString explicitDir = QDir(cwdTmp.path()).filePath(QStringLiteral("explicit"));
        const QString otherDir = QDir(cwdTmp.path()).filePath(QStringLiteral("other"));
        QVERIFY(QDir().mkpath(startDir));
        QVERIFY(QDir().mkpath(explicitDir));
        QVERIFY(QDir().mkpath(otherDir));
        ShellProfile startDirProf = winPwsh;
        startDirProf.startingDirectory = startDir;
        QCOMPARE(resolveInitialCwd(startDirProf, QString(), otherDir,
                                   ShellKind::PowerShell, currentTargetOs(), cwdTmp.path()),
                 startDir);
        QCOMPARE(resolveInitialCwd(startDirProf, explicitDir, otherDir,
                                   ShellKind::PowerShell, currentTargetOs(), cwdTmp.path()),
                 explicitDir);
    }

    [[maybe_unused]] static void testShellProfileSessionCliAndUi() {
        using namespace GhosttyUnionShell;
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        const QString histDir = QDir(rootTmp.path()).filePath(QStringLiteral("pane-history"));
        const QString profilesPath = QDir(rootTmp.path()).filePath(QStringLiteral("profiles.json"));

        const QByteArray prevSess = qgetenv("GHOSTTY_UNION_SESSION_PATH");
        const bool hadSess = qEnvironmentVariableIsSet("GHOSTTY_UNION_SESSION_PATH");
        const QByteArray prevHist = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const bool hadHist = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
        const QByteArray prevShell = qgetenv("GHOSTTY_UNION_SHELL");
        const bool hadShell = qEnvironmentVariableIsSet("GHOSTTY_UNION_SHELL");
        const QByteArray prevProf = qgetenv("GHOSTTY_UNION_PROFILES_PATH");
        const bool hadProf = qEnvironmentVariableIsSet("GHOSTTY_UNION_PROFILES_PATH");
        QSettings settings;
        const bool hadDefaultSetting = settings.contains(QStringLiteral("shell/defaultProfile"));
        const QVariant prevDefaultSetting = settings.value(QStringLiteral("shell/defaultProfile"));

        const auto restoreGuard = qScopeGuard([&]() {
            if (hadSess) qputenv("GHOSTTY_UNION_SESSION_PATH", prevSess); else qunsetenv("GHOSTTY_UNION_SESSION_PATH");
            if (hadHist) qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHist); else qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
            if (hadShell) qputenv("GHOSTTY_UNION_SHELL", prevShell); else qunsetenv("GHOSTTY_UNION_SHELL");
            if (hadProf) qputenv("GHOSTTY_UNION_PROFILES_PATH", prevProf); else qunsetenv("GHOSTTY_UNION_PROFILES_PATH");
            QSettings s;
            if (hadDefaultSetting) s.setValue(QStringLiteral("shell/defaultProfile"), prevDefaultSetting);
            else s.remove(QStringLiteral("shell/defaultProfile"));
        });

        qputenv("GHOSTTY_UNION_SESSION_PATH", sessionPath.toUtf8());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", histDir.toUtf8());
        qputenv("GHOSTTY_UNION_PROFILES_PATH", profilesPath.toUtf8());
        qunsetenv("GHOSTTY_UNION_SHELL");
        settings.remove(QStringLiteral("shell/defaultProfile"));

        // Mixed-shell SessionState v1 round-trip + legacy v1 compatibility + missing-profile fallback
        SessionSplitNode leaf1;
        leaf1.type = SessionSplitNode::Type::Terminal;
        leaf1.cwd = rootTmp.path();
        leaf1.active = true;
        leaf1.paneId = GhosttyUnionHistory::generatePaneId();
        leaf1.shellProfileId = QStringLiteral("bash");

        SessionSplitNode leaf2;
        leaf2.type = SessionSplitNode::Type::Terminal;
        leaf2.cwd = rootTmp.path();
        leaf2.paneId = GhosttyUnionHistory::generatePaneId();
        leaf2.shellProfileId = QStringLiteral("adhoc:sh");
        leaf2.shellProgram = QStringLiteral("/bin/sh");
        leaf2.shellArgs = QStringList{QStringLiteral("-i")};

        SessionSplitNode splitRoot;
        splitRoot.type = SessionSplitNode::Type::Split;
        splitRoot.orientation = Qt::Horizontal;
        splitRoot.ratios = {0.5, 0.5};
        splitRoot.children = {leaf1, leaf2};

        SessionState state;
        state.version = 1;
        state.windows.append(SessionWindowState{{}, false, 0, {SessionTabState{{}, false, splitRoot}}});
        QVERIFY(saveToFile(state, sessionPath));
        const auto reloaded = loadFromFile(sessionPath);
        QVERIFY(reloaded.has_value());
        const auto &rChildren = reloaded->windows[0].tabs[0].root.children;
        QCOMPARE(rChildren.size(), 2);
        QCOMPARE(rChildren[0].shellProfileId, QStringLiteral("bash"));
        QCOMPARE(rChildren[1].shellProfileId, QStringLiteral("adhoc:sh"));
        QCOMPARE(rChildren[1].shellProgram, QStringLiteral("/bin/sh"));
        QCOMPARE(rChildren[1].shellArgs, QStringList{QStringLiteral("-i")});

        // Legacy v1 JSON without shell fields loads cleanly
        const QJsonObject legacyObj{
            {QStringLiteral("version"), 1},
            {QStringLiteral("windows"), QJsonArray{QJsonObject{
                {QStringLiteral("activeTabIndex"), 0},
                {QStringLiteral("tabs"), QJsonArray{QJsonObject{
                    {QStringLiteral("splitTree"), QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("terminal")},
                        {QStringLiteral("cwd"), rootTmp.path()},
                        {QStringLiteral("active"), true},
                    }},
                }}},
            }}},
        };
        const auto legacyParsed = fromJson(legacyObj);
        QVERIFY(legacyParsed.has_value());
        QVERIFY(legacyParsed->windows[0].tabs[0].root.shellProfileId.isEmpty());

        // Missing saved profile triggers fallback diagnostic cleanly
        const ShellCatalog liveCat = discoverProfiles();
        const RestoreProfileResult missingRes = resolveProfileForRestore(
            QStringLiteral("wsl:RemovedDistro"), QString(), {}, liveCat);
        QVERIFY(missingRes.usedFallback);
        QVERIFY(missingRes.diagnostic.contains(QLatin1String("shell.profile.restore_fallback")));
        QVERIFY(missingRes.profile.isValid());

        // CLI profile & shell resolution
        const CliProfileResult emptyCli = resolveCliProfile(QString(), QString(), liveCat);
        QVERIFY(!emptyCli.profile.has_value());
        QVERIFY(!emptyCli.bypassSessionRestore);

        const ShellProfile &firstProf = liveCat.visibleProfiles.first();
        const CliProfileResult byName = resolveCliProfile(firstProf.displayName.toUpper(), QString(), liveCat);
        QVERIFY(byName.profile.has_value());
        QCOMPARE(byName.profile->id, firstProf.id);
        QVERIFY(byName.bypassSessionRestore);

        const CliProfileResult unknownCli = resolveCliProfile(QStringLiteral("no-such-profile"), QString(), liveCat);
        QVERIFY(unknownCli.profile.has_value());
        QVERIFY(unknownCli.bypassSessionRestore);
        QVERIFY(!unknownCli.warnings.isEmpty());

        const CliProfileResult dualCli = resolveCliProfile(firstProf.id, QStringLiteral("/bin/sh"), liveCat);
        QVERIFY(dualCli.profile.has_value());
        QCOMPARE(dualCli.profile->program, QStringLiteral("/bin/sh"));
        QVERIFY(!dualCli.warnings.isEmpty());

        // Built binary --help documents --profile and --shell cleanly alongside existing flags
        const QString appBin = QDir(QCoreApplication::applicationDirPath()).filePath(
#ifdef Q_OS_WIN
            QStringLiteral("ghostty-union.exe")
#else
            QStringLiteral("ghostty-union")
#endif
        );
        if (QFileInfo::exists(appBin)) {
            QProcess helpProc;
            helpProc.start(appBin, QStringList{QStringLiteral("--help")});
            QVERIFY(helpProc.waitForFinished(5000));
            QCOMPARE(helpProc.exitCode(), 0);
            const QString helpOut = QString::fromUtf8(helpProc.readAllStandardOutput());
            QVERIFY(helpOut.contains(QLatin1String("--profile")));
            QVERIFY(helpOut.contains(QLatin1String("--shell")));
            QVERIFY(helpOut.contains(QLatin1String("--working-directory")));
        }

#ifndef Q_OS_WIN
        // POSIX live UI, multi-shell panes, split inheritance, non-history /bin/sh, and spawn failure exit(127)
        const QString bashExe = QStandardPaths::findExecutable(QStringLiteral("bash"));
        const QString shExe = QStandardPaths::findExecutable(QStringLiteral("sh"));
        QVERIFY(!shExe.isEmpty());

        ShellProfile shProf;
        shProf.id = QStringLiteral("sh");
        shProf.displayName = QStringLiteral("POSIX Shell (sh)");
        shProf.program = shExe;
        shProf.kind = ShellKind::PosixSh;

        ShellProfile secondProf = shProf;
        if (!bashExe.isEmpty()) {
            secondProf.id = QStringLiteral("bash");
            secondProf.displayName = QStringLiteral("Bash");
            secondProf.program = bashExe;
            secondProf.kind = ShellKind::PosixBash;
        }

        // Open two MainWindows to verify +/▾ chrome, Set Default Profile persistence, and cross-window tooltip sync
        MainWindow winA(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge, shProf);
        MainWindow winB(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge, shProf);
        winA.resize(900, 600);
        winB.resize(900, 600);
        winA.show();
        winB.show();
        QVERIFY(QTest::qWaitForWindowExposed(&winA));
        QVERIFY(QTest::qWaitForWindowExposed(&winB));

        auto *plusA = winA.findChild<QToolButton *>(QStringLiteral("newTabButton"));
        auto *dropA = winA.findChild<QToolButton *>(QStringLiteral("shellProfileMenuButton"));
        auto *plusB = winB.findChild<QToolButton *>(QStringLiteral("newTabButton"));
        QVERIFY(plusA && dropA && plusB);
        // Dropdown button matches "+" new tab button dimensions and vertical alignment with the tab bar
        QCOMPARE(dropA->size(), plusA->size());
        QCOMPARE(dropA->geometry().top(), plusA->geometry().top());
        QVERIFY(dropA->height() >= 27);

        // Initial tab fallback title reflects shProf rather than hardcoded "zsh"
        auto *tabsA = winA.findChild<QTabWidget *>();
        QVERIFY(tabsA != nullptr);
        QVERIFY(std::abs(plusA->mapTo(&winA, QPoint(0, 0)).y() -
                         tabsA->tabBar()->mapTo(&winA, QPoint(0, 3)).y()) <= 1);
        auto *pane0 = qobject_cast<TerminalTabPane *>(tabsA->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        QCOMPARE(pane0->activeTerminal()->shellProfile().id, shProf.id);
        QCOMPARE(tabsA->tabText(0), shProf.displayName);

        // /bin/sh pane must not create an orphan .history file on disk
        QTest::qWait(250);
        QVERIFY(!QFileInfo::exists(pane0->activeTerminal()->historyFilePath()));

        // Plain split inherits active pane's shell (shProf); explicit split-with-profile uses secondProf
        TerminalWidget *shTerm0 = pane0->activeTerminal();
        pane0->splitActive(Qt::Horizontal);
        QCOMPARE(pane0->activeTerminal()->shellProfile().id, shProf.id);
        pane0->splitActive(Qt::Vertical, secondProf);
        TerminalWidget *secondTerm = pane0->activeTerminal();
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);

        // Verify live mixed-shell panes execute commands independently in the same window
        winA.raise();
        winA.activateWindow();
        QApplication::processEvents();
        QTest::mouseClick(shTerm0, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        shTerm0->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->hasFocus(), 2000);
        QTest::keyClicks(shTerm0, QStringLiteral("echo __MIXED_SH_OK__"));
        QTest::keyClick(shTerm0, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->plainTextSnapshot().contains(QLatin1String("__MIXED_SH_OK__")),
                                 kLiveShellTimeoutMs);

        QTest::mouseClick(secondTerm, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        secondTerm->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->hasFocus(), 2000);
        QTest::keyClicks(secondTerm, QStringLiteral("echo __MIXED_SECOND_OK__"));
        QTest::keyClick(secondTerm, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->plainTextSnapshot().contains(QLatin1String("__MIXED_SECOND_OK__")),
                                 kLiveShellTimeoutMs);

        // Pick a discovered profile distinct from secondProf (or register an isolated custom sh profile
        // in the temp profiles.json on minimal hosts where /bin/sh is symlinked to bash and no other shell exists).
        ShellProfile switchTargetProf;
        for (const ShellProfile &cand : discoverProfiles().visibleProfiles) {
            if (cand.id.compare(secondProf.id, Qt::CaseInsensitive) != 0) {
                switchTargetProf = cand;
                break;
            }
        }
        if (!switchTargetProf.isValid()) {
            QFile pf(profilesPath);
            QVERIFY(pf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            pf.write(QJsonDocument(QJsonObject{
                         {QStringLiteral("profiles"),
                          QJsonArray{QJsonObject{
                              {QStringLiteral("id"), QStringLiteral("custom-alt-sh")},
                              {QStringLiteral("name"), QStringLiteral("Alt POSIX Shell")},
                              {QStringLiteral("program"), shExe},
                          }}},
                     })
                         .toJson(QJsonDocument::Compact));
            pf.close();
            for (const ShellProfile &cand : discoverProfiles().visibleProfiles) {
                if (cand.id == QLatin1String("custom-alt-sh")) {
                    switchTargetProf = cand;
                    break;
                }
            }
        }
        QVERIFY(switchTargetProf.isValid());
        QVERIFY(switchTargetProf.id.compare(secondProf.id, Qt::CaseInsensitive) != 0);

        // Terminal context menu exposes Switch Pane Shell, Split Right With Shell, and Split Down With Shell
        QTest::mouseClick(secondTerm, Qt::RightButton, Qt::NoModifier, QPoint(24, 24));
        QMenu *termCtxMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (termCtxMenu = secondTerm->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                termCtxMenu->isVisible(),
            2000);
        auto *switchPaneMenu = termCtxMenu->findChild<QMenu *>(QStringLiteral("switchShellMenu"));
        QVERIFY(switchPaneMenu != nullptr);
        QVERIFY(termCtxMenu->findChild<QMenu *>(QStringLiteral("splitRightWithShellMenu")) != nullptr);
        QVERIFY(termCtxMenu->findChild<QMenu *>(QStringLiteral("splitDownWithShellMenu")) != nullptr);

        // Switch ONLY secondTerm in place from secondProf -> switchTargetProf without disturbing sibling shTerm0
        const QString prevPaneId = secondTerm->paneId();
        QAction *switchTargetAct = nullptr;
        for (QAction *a : switchPaneMenu->actions()) {
            if (a->data().toString().compare(switchTargetProf.id, Qt::CaseInsensitive) == 0) {
                switchTargetAct = a;
                break;
            }
        }
        QVERIFY(switchTargetAct != nullptr);
        switchTargetAct->trigger();
        termCtxMenu->close();
        QCOMPARE(secondTerm->shellProfile().id, switchTargetProf.id);
        QVERIFY(secondTerm->paneId() != prevPaneId);
        QCOMPARE(pane0->terminalCount(), 3);
        QCOMPARE(shTerm0->shellProfile().id, shProf.id);

        // Verify switched pane executes live commands in the new shell while sibling remains alive
        winA.activateWindow();
        QApplication::processEvents();
        QTest::mouseClick(secondTerm, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        secondTerm->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->hasFocus(), 2000);
        QTest::keyClicks(secondTerm, QStringLiteral("echo __SWITCHED_PANE_OK__"));
        QTest::keyClick(secondTerm, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->plainTextSnapshot().contains(QLatin1String("__SWITCHED_PANE_OK__")),
                                 kLiveShellTimeoutMs);

        winA.activateWindow();
        QApplication::processEvents();
        QTest::mouseClick(shTerm0, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        shTerm0->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->hasFocus(), 2000);
        QTest::keyClicks(shTerm0, QStringLiteral("echo __SIBLING_ALIVE_OK__"));
        QTest::keyClick(shTerm0, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->plainTextSnapshot().contains(QLatin1String("__SIBLING_ALIVE_OK__")),
                                 kLiveShellTimeoutMs);

        // Focus secondTerm again and switch it back to secondProf via the tab-bar dropdown's Switch Current Pane Shell menu
        QTest::mouseClick(secondTerm, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        secondTerm->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(pane0->activeTerminal() == secondTerm, 2000);
        QTest::mouseClick(dropA, Qt::LeftButton);
        QMenu *switchDropdown = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (switchDropdown = winA.findChild<QMenu *>(QStringLiteral("shellProfileMenu"))) != nullptr &&
                switchDropdown->isVisible(),
            2000);
        auto *dropSwitchSub = switchDropdown->findChild<QMenu *>(QStringLiteral("dropdownSwitchPaneShellMenu"));
        QVERIFY(dropSwitchSub != nullptr);
        QAction *switchBackAct = nullptr;
        for (QAction *a : dropSwitchSub->actions()) {
            if (a->data().toString().compare(secondProf.id, Qt::CaseInsensitive) == 0) {
                switchBackAct = a;
                break;
            }
        }
        QVERIFY(switchBackAct != nullptr);
        switchBackAct->trigger();
        switchDropdown->close();
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);
        QCOMPARE(shTerm0->shellProfile().id, shProf.id);

        // Tab context menu exposes New Tab With Shell, Switch Active Pane Shell, and Duplicate Tab
        QTabBar *tabBarA = tabsA->tabBar();
        QVERIFY(tabBarA != nullptr);
        const QPoint tab0Center = tabBarA->tabRect(0).center();
        QContextMenuEvent tabCtxEv(QContextMenuEvent::Mouse, tab0Center, tabBarA->mapToGlobal(tab0Center));
        QCoreApplication::sendEvent(tabBarA, &tabCtxEv);
        QMenu *tabCtxMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (tabCtxMenu = winA.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr &&
                tabCtxMenu->isVisible(),
            2000);
        QVERIFY(tabCtxMenu->findChild<QMenu *>(QStringLiteral("newTabWithShellMenu")) != nullptr);
        QVERIFY(tabCtxMenu->findChild<QMenu *>(QStringLiteral("switchTabShellMenu")) != nullptr);
        QAction *dupAct = nullptr;
        for (QAction *a : tabCtxMenu->actions()) {
            if (a->text() == QLatin1String("Duplicate Tab")) {
                dupAct = a;
                break;
            }
        }
        QVERIFY(dupAct != nullptr);
        dupAct->trigger();
        tabCtxMenu->close();
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(tabsA->count(), 2);
        auto *dupPane = qobject_cast<TerminalTabPane *>(tabsA->widget(1));
        QVERIFY(dupPane && dupPane->activeTerminal());
        QCOMPARE(dupPane->activeTerminal()->shellProfile().id, secondProf.id);

        // Set Default Profile via dropdown updates QSettings and both open windows' "+" tooltips
        QTest::mouseClick(dropA, Qt::LeftButton);
        QMenu *pickerMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((pickerMenu = winA.findChild<QMenu *>(QStringLiteral("shellProfileMenu"))) != nullptr &&
                                     pickerMenu->isVisible(),
                                 2000);
        auto *defaultSub = pickerMenu->findChild<QMenu *>(QStringLiteral("setDefaultProfileMenu"));
        QVERIFY(defaultSub != nullptr);
        QAction *pickDefaultAct = nullptr;
        for (QAction *a : defaultSub->actions()) {
            if (a->data().toString() == secondProf.id) {
                pickDefaultAct = a;
                break;
            }
        }
        QVERIFY(pickDefaultAct != nullptr);
        pickDefaultAct->trigger();
        pickerMenu->close();
        QCOMPARE(loadDefaultProfileId(), secondProf.id);
        QVERIFY(plusA->toolTip().contains(secondProf.displayName));
        QVERIFY(plusB->toolTip().contains(secondProf.displayName));

        // Clicking "+" opens a new tab with the persisted default profile
        QTest::mouseClick(plusA, Qt::LeftButton);
        QCOMPARE(tabsA->count(), 3);
        auto *pane2 = qobject_cast<TerminalTabPane *>(tabsA->widget(2));
        QVERIFY(pane2 && pane2->activeTerminal());
        QCOMPARE(pane2->activeTerminal()->shellProfile().id, secondProf.id);

        // S-2.1: Selecting a top-level profile directly from the dropdown menu opens a new tab with that profile
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::mouseClick(dropA, Qt::LeftButton);
        QMenu *newTabDropMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (newTabDropMenu = winA.findChild<QMenu *>(QStringLiteral("shellProfileMenu"))) != nullptr &&
                newTabDropMenu->isVisible(),
            2000);
        QAction *newTabTopAct = nullptr;
        for (QAction *a : newTabDropMenu->actions()) {
            if (a->data().toString().compare(switchTargetProf.id, Qt::CaseInsensitive) == 0) {
                newTabTopAct = a;
                break;
            }
        }
        QVERIFY(newTabTopAct != nullptr);
        newTabTopAct->trigger();
        newTabDropMenu->close();
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(tabsA->count(), 4);
        auto *pane3 = qobject_cast<TerminalTabPane *>(tabsA->widget(3));
        QVERIFY(pane3 && pane3->activeTerminal());
        QCOMPARE(pane3->activeTerminal()->shellProfile().id, switchTargetProf.id);

        // S-5.2: MainWindow session restore with missing profile ID falls back cleanly to default profile
        {
            SessionSplitNode missingLeaf;
            missingLeaf.type = SessionSplitNode::Type::Terminal;
            missingLeaf.cwd = rootTmp.path();
            missingLeaf.active = true;
            missingLeaf.paneId = GhosttyUnionHistory::generatePaneId();
            missingLeaf.shellProfileId = QStringLiteral("wsl:RemovedDistro");
            SessionWindowState restoreWinState{{}, false, 0, {SessionTabState{{}, false, missingLeaf}}};
            MainWindow restoredWin(restoreWinState, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            auto *rTabs = restoredWin.findChild<QTabWidget *>();
            QVERIFY(rTabs && rTabs->count() == 1);
            auto *rPane = qobject_cast<TerminalTabPane *>(rTabs->widget(0));
            QVERIFY(rPane && rPane->activeTerminal());
            QCOMPARE(rPane->activeTerminal()->shellProfile().id, secondProf.id);
        }

        // POSIX SHELL=/bin/sh on hosts where /bin/sh -> bash must still discover bash
        if (!bashExe.isEmpty()) {
            ShellDiscoveryContext shEnvCtx;
            shEnvCtx.targetOs = TargetOs::Linux;
            shEnvCtx.posixEnvShellOverride = shExe;
            shEnvCtx.profilesConfigPath = profilesPath;
            const ShellCatalog shEnvCat = discoverProfiles(shEnvCtx);
            QVERIFY(findProfileByIdOrName(shEnvCat.visibleProfiles, QStringLiteral("sh")).has_value());
            QVERIFY(findProfileByIdOrName(shEnvCat.visibleProfiles, QStringLiteral("bash")).has_value());
        }

        // Custom Zsh profile env.ZDOTDIR is preserved across the per-pane Zsh history wrapper
        const QString zshExe = QStandardPaths::findExecutable(QStringLiteral("zsh"));
        if (!zshExe.isEmpty()) {
            const QString customZdot = QDir(rootTmp.path()).filePath(QStringLiteral("custom-zdotdir"));
            QVERIFY(QDir().mkpath(customZdot));
            const QString markerFile = QDir(rootTmp.path()).filePath(QStringLiteral("zshrc-loaded.ok"));
            QFile zrc(QDir(customZdot).filePath(QStringLiteral(".zshrc")));
            QVERIFY(zrc.open(QIODevice::WriteOnly | QIODevice::Truncate));
            zrc.write(QStringLiteral("touch \"%1\"\n").arg(markerFile).toUtf8());
            zrc.close();

            ShellProfile zdotProf;
            zdotProf.id = QStringLiteral("custom:zdot-zsh");
            zdotProf.displayName = QStringLiteral("Custom Zsh");
            zdotProf.program = zshExe;
            zdotProf.kind = ShellKind::PosixZsh;
            zdotProf.env.insert(QStringLiteral("ZDOTDIR"), customZdot);
            TerminalWidget zdotTerm(rootTmp.path(), nullptr, /*startShell=*/true, {}, zdotProf);
            zdotTerm.resize(640, 400);
            zdotTerm.show();
            QVERIFY(QTest::qWaitForWindowExposed(&zdotTerm));
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(markerFile), kLiveShellTimeoutMs);
        }

        // Invalid executable fails pre-fork validation deterministically and emits exited(127)
        ShellProfile missingBin;
        missingBin.id = QStringLiteral("custom:missing");
        missingBin.displayName = QStringLiteral("Missing Shell");
        missingBin.program = QDir(rootTmp.path()).filePath(QStringLiteral("does-not-exist-shell"));
        missingBin.kind = ShellKind::Custom;

        // Switching a LIVE pane to a missing binary or bad-shebang (+x) script rolls back atomically without closing the pane
        QVERIFY(!secondTerm->switchShellProfile(missingBin));
        QCoreApplication::processEvents();
        QVERIFY(winA.isVisible());
        QCOMPARE(pane0->terminalCount(), 3);
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);

        const QString badShebangPath = QDir(rootTmp.path()).filePath(QStringLiteral("bad-shebang.sh"));
        {
            QFile sf(badShebangPath);
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            sf.write("#!/bin/sh\r\nexec /bin/sh \"$@\"\r\n");
            sf.close();
            QVERIFY(sf.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        }
        ShellProfile badShebangProf;
        badShebangProf.id = QStringLiteral("custom:bad-shebang");
        badShebangProf.displayName = QStringLiteral("Bad Shebang");
        badShebangProf.program = badShebangPath;
        badShebangProf.kind = ShellKind::Custom;
        QVERIFY(!secondTerm->switchShellProfile(badShebangProf));
        QCoreApplication::processEvents();
        QVERIFY(winA.isVisible());
        QCOMPARE(pane0->terminalCount(), 3);
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);

        // Fresh pane spawn failure emits exited(127)
        TerminalWidget badTerm(rootTmp.path(), nullptr, /*startShell=*/true, {}, missingBin);
        QSignalSpy exitSpy(&badTerm, &TerminalWidget::exited);
        badTerm.resize(640, 400);
        badTerm.show();
        QVERIFY(QTest::qWaitForWindowExposed(&badTerm));
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 3000);
        QCOMPARE(exitSpy.first().at(1).toInt(), 127);

        // Generation guard: switching immediately after queued spawn failure cancels stale exited(127)
        TerminalWidget recoverTerm(rootTmp.path(), nullptr, /*startShell=*/true, {}, missingBin);
        QSignalSpy recoverExitSpy(&recoverTerm, &TerminalWidget::exited);
        recoverTerm.resize(640, 400);
        recoverTerm.show();
        QVERIFY(QTest::qWaitForWindowExposed(&recoverTerm));
        QVERIFY(recoverTerm.switchShellProfile(shProf));
        QTest::qWait(200);
        QCOMPARE(recoverExitSpy.count(), 0);
        QCOMPARE(recoverTerm.shellProfile().id, shProf.id);

        // Eager GHOSTTY_UNION_SHELL resolution sets m_shellProfile at construction time
        qputenv("GHOSTTY_UNION_SHELL", shExe.toUtf8());
        TerminalWidget envTerm(rootTmp.path(), nullptr, /*startShell=*/false);
        QCOMPARE(envTerm.shellProfile().kind, ShellKind::PosixSh);
        QCOMPARE(envTerm.shellProfile().program, shExe);
#endif
    }

    [[maybe_unused]] static void testLiveShellEnvironmentIsolationAndHostHomeProtection() {
        QVERIFY(g_shellIsolation && g_shellIsolation->isActive());
        QVERIFY(QStandardPaths::isTestModeEnabled());
        const QString sandboxRoot = QDir::cleanPath(g_shellIsolation->rootPath());
        auto verifyUnderSandbox = [&](const char *varName) {
            const QString val = QDir::cleanPath(qEnvironmentVariable(varName));
            QVERIFY2(!val.isEmpty(), varName);
            QVERIFY2(val.startsWith(sandboxRoot),
                     qPrintable(QStringLiteral("%1=%2").arg(QLatin1String(varName), val)));
        };
        verifyUnderSandbox("GHOSTTY_UNION_HISTORY_DIR");
        verifyUnderSandbox("GHOSTTY_UNION_CONFIG_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_PROFILES_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_WORKSPACES_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_SESSION_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_UPDATE_STATE_PATH");
#ifndef Q_OS_WIN
        verifyUnderSandbox("HOME");
        verifyUnderSandbox("ZDOTDIR");
        verifyUnderSandbox("XDG_CONFIG_HOME");
        verifyUnderSandbox("XDG_DATA_HOME");
        verifyUnderSandbox("XDG_CACHE_HOME");
        verifyUnderSandbox("XDG_STATE_HOME");
        const QString isoHome = QDir::cleanPath(qEnvironmentVariable("HOME"));
        QCOMPARE(isoHome, QDir::cleanPath(g_shellIsolation->homePath()));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), isoHome);
        QCOMPARE(QDir::cleanPath(QDir::homePath()), isoHome);
        QVERIFY(QFileInfo::exists(QDir(isoHome).filePath(QStringLiteral(".zshenv"))));
        QVERIFY(QFileInfo::exists(QDir(isoHome).filePath(QStringLiteral(".zshrc"))));
        QVERIFY(!qEnvironmentVariableIsSet("HISTFILE"));
        QVERIFY(!qEnvironmentVariableIsSet("ENV"));
        QVERIFY(!qEnvironmentVariableIsSet("BASH_ENV"));
        QVERIFY(!qEnvironmentVariableIsSet("ZSH_COMPDUMP"));

        // Verify ShellTestIsolation defeats a hostile external host HOME with a pre-existing
        // .zsh_history.LOCK and blocking .zshrc/.zshenv, spawns a live shell within timeout,
        // leaves hostile dotfiles untouched, and cleans up + restores env on teardown.
        QTemporaryDir hostileHome;
        QVERIFY(hostileHome.isValid());
        const QString hostileMarker = hostileHome.filePath(QStringLiteral("hostile-rc-ran"));
        const QString hostileHist = hostileHome.filePath(QStringLiteral(".zsh_history"));
        const QString hostileLock = hostileHome.filePath(QStringLiteral(".zsh_history.LOCK"));
        const QString hostilePaneHist = hostileHome.filePath(QStringLiteral(".config/ghostty-union/pane-history"));
        auto writeHostile = [](const QString &path, const QByteArray &data) -> bool {
            QFile f(path);
            return f.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   f.write(data) == static_cast<qint64>(data.size()) && f.flush();
        };
        QVERIFY(writeHostile(hostileHist, QByteArrayLiteral("echo host_history\n")));
        QVERIFY(writeHostile(hostileLock, QByteArrayLiteral("stale-lock\n")));
        const QByteArray hostileRc =
            QStringLiteral("touch \"%1\"; sleep 10; exit 99\n").arg(hostileMarker).toUtf8();
        QVERIFY(writeHostile(hostileHome.filePath(QStringLiteral(".zshrc")), hostileRc));
        QVERIFY(writeHostile(hostileHome.filePath(QStringLiteral(".zshenv")), hostileRc));

        const QByteArray savedHome = qgetenv("HOME");
        const QByteArray savedZdot = qgetenv("ZDOTDIR");
        const QByteArray savedHistDir = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const auto restoreOuter = qScopeGuard([&]() {
            qputenv("HOME", savedHome);
            qputenv("ZDOTDIR", savedZdot);
            qputenv("GHOSTTY_UNION_HISTORY_DIR", savedHistDir);
            qunsetenv("HISTFILE");
        });

        qputenv("HOME", hostileHome.path().toUtf8());
        qputenv("ZDOTDIR", hostileHome.path().toUtf8());
        qputenv("HISTFILE", hostileHist.toUtf8());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", hostilePaneHist.toUtf8());

        QString innerRoot;
        {
            GhosttyUnionTest::ShellTestIsolation innerIso;
            QVERIFY(innerIso.activate(/*isolateQtGlobals=*/false));
            innerRoot = innerIso.rootPath();
            QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(innerIso.homePath()));
            QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(innerIso.homePath()));
            QCOMPARE(QDir::cleanPath(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR")),
                     QDir::cleanPath(innerIso.historyPath()));
            QVERIFY(!qEnvironmentVariableIsSet("HISTFILE"));

            GhosttyUnionShell::ShellProfile prof;
            const QString zshExe = QStandardPaths::findExecutable(QStringLiteral("zsh"));
            if (!zshExe.isEmpty()) {
                prof.id = QStringLiteral("zsh");
                prof.displayName = QStringLiteral("Zsh");
                prof.program = zshExe;
                prof.kind = GhosttyUnionShell::ShellKind::PosixZsh;
            } else {
                prof.id = QStringLiteral("sh");
                prof.displayName = QStringLiteral("sh");
                prof.program = QStringLiteral("/bin/sh");
                prof.kind = GhosttyUnionShell::ShellKind::PosixSh;
            }
            TerminalWidget term(innerIso.homePath(), nullptr, /*startShell=*/true, {}, prof);
            term.resize(640, 360);
            term.show();
            QVERIFY(QTest::qWaitForWindowExposed(&term));
            term.setFocus();
            QTest::keyClicks(&term, QStringLiteral("echo __ISOLATED_LIVE_OK__"));
            QTest::keyClick(&term, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(
                term.plainTextSnapshot().contains(QLatin1String("__ISOLATED_LIVE_OK__")),
                kLiveShellTimeoutMs);
        }

        QVERIFY(!QDir(innerRoot).exists());
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(hostileHome.path()));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(hostileHome.path()));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HISTFILE")), QDir::cleanPath(hostileHist));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR")),
                 QDir::cleanPath(hostilePaneHist));
        QVERIFY(!QFileInfo::exists(hostileMarker));
        QVERIFY(!QFileInfo::exists(hostilePaneHist));
        QFile lockCheck(hostileLock);
        QVERIFY(lockCheck.open(QIODevice::ReadOnly));
        QCOMPARE(lockCheck.readAll(), QByteArrayLiteral("stale-lock\n"));
        QFile histCheck(hostileHist);
        QVERIFY(histCheck.open(QIODevice::ReadOnly));
        QCOMPARE(histCheck.readAll(), QByteArrayLiteral("echo host_history\n"));
#endif
    }
};

#include "smoke_test.moc"

} // namespace

QTEST_MAIN(GhosttyUnionSmokeTest)
