#include "CommandFilter.h"
#include "SessionState.h"
#include "TestStderrCapture.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceStore.h"

#include <QtCore>
#include <QtTest/QtTest>

#ifndef Q_OS_WIN
#include <termios.h>
#endif

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::StderrCapture;

namespace {

QByteArray fileSha256(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256) : QByteArray{};
}

WorkspacePreset makePreset(const QString &id, const QString &name) {
    WorkspacePreset p{id, name, 0, {WorkspaceTabSpec{QStringLiteral("Main"), false, {}}}};
    p.tabs[0].root.pane.label = QStringLiteral("API");
    p.tabs[0].root.pane.active = true;
    return p;
}

SavedCommand makeCmd(const QString &text, CommandScope scope = CommandScope::Global,
                     const QString &presetId = {}, const QString &paneLabel = {}) {
    return SavedCommand{{}, {}, text, scope, presetId, paneLabel, 0};
}

} // namespace

class WorkspaceStoreTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testAtomicSavePermissionsAndReadOnlySiblingFiles();
    void testJsonSchemaRoundTripRatioNormalizationAndNoPaneIds();
    void testCommandCrudScopingReorderAndCascadeDelete();
    void testCommandValidationAndSameScopeDuplicates();
    void testCorruptWrongVersionAndOversizedNonClobbering();
    void testConcurrentWritesAndPostLockRevalidation();
    void testWatcherExternalReloadSuppressesSelfLoop();
    void testCommandFilterPrivacyEchoOffAndSensitiveCatalog();
};

void WorkspaceStoreTest::testAtomicSavePermissionsAndReadOnlySiblingFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cfgPath = dir.filePath(QStringLiteral("config.toml"));
    const QString profPath = dir.filePath(QStringLiteral("profiles.json"));
    const QString sessPath = dir.filePath(QStringLiteral("session.json"));
    const QString wsPath = dir.filePath(QStringLiteral("nested/workspaces.json"));
    for (const QString &p : {cfgPath, profPath, sessPath}) {
        QFile f(p);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write("original-sentinel-data\n"), qint64(23));
    }
    const QByteArray cfgHash = fileSha256(cfgPath);
    const QByteArray profHash = fileSha256(profPath);
    const QByteArray sessHash = fileSha256(sessPath);

    WorkspaceRegistry reg(wsPath);
    QVERIFY(!reg.hasCorruptFileOnDisk());
    QString commitLog;
    {
        StderrCapture cap;
        QVERIFY(reg.upsertPreset(makePreset(QStringLiteral("backend"), QStringLiteral("Backend Dev"))));
        commitLog = cap.take();
    }
    QVERIFY(commitLog.contains(QStringLiteral("event_name=workspace.store.commit")));
    QVERIFY(commitLog.contains(QStringLiteral("outcome=committed")));
    QVERIFY(commitLog.contains(QStringLiteral("epoch=1")));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("git status -sb"))));
    QVERIFY(QFileInfo::exists(wsPath));
#ifndef Q_OS_WIN
    const auto perms = QFileInfo(wsPath).permissions();
    QVERIFY(perms.testFlag(QFileDevice::ReadOwner) && perms.testFlag(QFileDevice::WriteOwner));
    QVERIFY(!perms.testFlag(QFileDevice::ReadGroup) && !perms.testFlag(QFileDevice::ReadOther));
#endif
    QCOMPARE(fileSha256(cfgPath), cfgHash);
    QCOMPARE(fileSha256(profPath), profHash);
    QCOMPARE(fileSha256(sessPath), sessHash);
}

void WorkspaceStoreTest::testJsonSchemaRoundTripRatioNormalizationAndNoPaneIds() {
    GhosttyUnionSession::SessionWindowState win;
    GhosttyUnionSession::SessionTabState tab;
    tab.customTitle = QStringLiteral("Fullstack");
    tab.root.type = GhosttyUnionSession::SessionSplitNode::Type::Split;
    tab.root.orientation = Qt::Horizontal;
    tab.root.ratios = {35.0, 65.0};

    GhosttyUnionSession::SessionSplitNode left;
    left.paneId = QStringLiteral("0123456789abcdef0123456789abcdef");
    left.cwd = QDir::tempPath();
    left.shellProfileId = QStringLiteral("builtin:zsh");
    left.active = true;

    GhosttyUnionSession::SessionSplitNode wrap;
    wrap.type = GhosttyUnionSession::SessionSplitNode::Type::Split;
    wrap.orientation = Qt::Vertical;
    wrap.ratios = {1.0};
    GhosttyUnionSession::SessionSplitNode right;
    right.paneId = QStringLiteral("fedcba9876543210fedcba9876543210");
    right.shellProfileId = QStringLiteral("builtin:bash");
    wrap.children.append(right);
    tab.root.children = {left, wrap};
    win.tabs.append(tab);

    WorkspacePreset captured =
        capturePresetFromSession(QStringLiteral("fullstack"), QStringLiteral("Fullstack"), win);
    QVERIFY(captured.isValid());
    captured.tabs[0].root.children[0].pane.label = QStringLiteral("API");
    captured.tabs[0].root.children[1].pane.label = QStringLiteral("Logs");

    WorkspaceDocument doc;
    doc.revision = 4;
    doc.presets.append(captured);
    const QJsonObject obj = documentToJson(doc);
    const QByteArray rawJson = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    QCOMPARE(obj.value(QStringLiteral("version")).toInt(), 1);
    QCOMPARE(obj.value(QStringLiteral("revision")).toInteger(), qint64(4));
    QVERIFY(obj.contains(QStringLiteral("presets")) && obj.contains(QStringLiteral("commands")));
    QVERIFY(!rawJson.contains("paneId") && !rawJson.contains("0123456789abcdef"));

    QString err;
    const auto rt = documentFromJson(obj, &err);
    QVERIFY2(rt.has_value(), qPrintable(err));
    const auto &rtRoot = rt->presets[0].tabs[0].root;
    QCOMPARE(rtRoot.type, WorkspaceSplitNode::Type::Split);
    QCOMPARE(rtRoot.children.size(), 2);
    QCOMPARE(rtRoot.children[1].type, WorkspaceSplitNode::Type::Pane);
    QVERIFY(qAbs(rtRoot.ratios[0] - 0.35) < 0.001 && qAbs(rtRoot.ratios[1] - 0.65) < 0.001);

    QList<QString> labels;
    const auto sessionTab = toSessionTabState(rt->presets[0].tabs[0], &labels);
    QCOMPARE(labels, QList<QString>({QStringLiteral("API"), QStringLiteral("Logs")}));
    QVERIFY(sessionTab.root.children[0].paneId.isEmpty() && sessionTab.root.children[1].paneId.isEmpty());
}

void WorkspaceStoreTest::testCommandCrudScopingReorderAndCascadeDelete() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(QStringLiteral("workspaces.json"));

    WorkspaceRegistry reg(wsPath);
    QVERIFY(reg.upsertPreset(makePreset(QStringLiteral("backend-dev"), QStringLiteral("Backend Dev"))));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("  git status -sb  "))));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("cargo test"), CommandScope::Preset, QStringLiteral("backend-dev"))));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("cargo run --bin api"), CommandScope::Pane, QStringLiteral("backend-dev"), QStringLiteral("API"))));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("git diff --stat"))));

    const QList<SavedCommand> init = reg.commands();
    QCOMPARE(init.size(), 4);
    QCOMPARE(init[0].command, QStringLiteral("git status -sb"));
    QCOMPARE(reg.applicableCommands(QStringLiteral("backend-dev"), QStringLiteral("API")).size(), 4);
    QCOMPARE(reg.applicableCommands(QStringLiteral("backend-dev"), QStringLiteral("Logs")).size(), 3);
    QCOMPARE(reg.applicableCommands({}, {}).size(), 2);

    SavedCommand edited = init[0];
    edited.label = QStringLiteral("Short Status");
    QVERIFY(reg.upsertCommand(edited));
    QVERIFY(reg.reorderCommands({init[3].id, init[0].id, init[1].id, init[2].id}));
    QVERIFY(reg.deleteCommand(init[3].id));

    WorkspaceRegistry reloaded(wsPath);
    QCOMPARE(reloaded.commands().size(), 3);
    QCOMPARE(reloaded.commands()[0].label, QStringLiteral("Short Status"));
    QCOMPARE(reloaded.commandCountForPreset(QStringLiteral("backend-dev")), 2);
    QVERIFY(reloaded.deletePreset(QStringLiteral("backend-dev")));
    QVERIFY(reloaded.presets().isEmpty());
    QCOMPARE(reloaded.commands().size(), 1);
    QCOMPARE(reloaded.commands()[0].command, QStringLiteral("git status -sb"));
}

void WorkspaceStoreTest::testCommandValidationAndSameScopeDuplicates() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    QVERIFY(reg.upsertPreset(makePreset(QStringLiteral("backend-dev"), QStringLiteral("Backend Dev"))));

    const QList<QString> badInputs = {
        QStringLiteral(""), QStringLiteral("   "), QString(kMaxCommandLength + 1, QLatin1Char('a')),
        QStringLiteral("echo hi\recho bye"), QStringLiteral("echo hi\necho bye"), QStringLiteral("echo hi\n"),
        QString::fromLatin1("echo\0hi", 7), QStringLiteral("echo \x1b[31mred"),
        QStringLiteral("echo \x1b[201~evil"), QStringLiteral("echo ") + QChar(0x7F),
        QStringLiteral("echo ") + QChar(0x9B) + QStringLiteral("201~"),
    };
    QString valLog;
    {
        StderrCapture cap;
        for (const QString &bad : badInputs) {
            QString err;
            QVERIFY2(!reg.upsertCommand(makeCmd(bad), &err), qPrintable(bad));
            QVERIFY(!err.isEmpty());
        }
        valLog = cap.take();
    }
    QVERIFY(valLog.contains(QStringLiteral("event_name=workspace.command.validation_rejected")));
    QVERIFY(reg.commands().isEmpty());

    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("docker compose ps"))));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("tail -f api.log"), CommandScope::Pane, QStringLiteral("backend-dev"), QStringLiteral("API"))));
    QString dupErr;
    QVERIFY(!reg.upsertCommand(makeCmd(QStringLiteral("  docker compose ps  ")), &dupErr));
    QVERIFY(dupErr.contains(QStringLiteral("already"), Qt::CaseInsensitive));
    QVERIFY(!reg.upsertCommand(makeCmd(QStringLiteral("  tail -f api.log  "), CommandScope::Pane, QStringLiteral("BACKEND-DEV"), QStringLiteral("API")), &dupErr));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("docker compose ps"), CommandScope::Preset, QStringLiteral("backend-dev"))));
    QVERIFY(reg.upsertCommand(makeCmd(QStringLiteral("tail -f api.log"), CommandScope::Pane, QStringLiteral("backend-dev"), QStringLiteral("Logs"))));
    QCOMPARE(reg.commands().size(), 4);
}

void WorkspaceStoreTest::testCorruptWrongVersionAndOversizedNonClobbering() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString corruptPath = dir.filePath(QStringLiteral("corrupt.json"));
    const QByteArray broken("{ \"version\": 1, \"presets\": [");
    {
        QFile f(corruptPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(broken), broken.size());
    }
    QString corruptLog;
    std::unique_ptr<WorkspaceRegistry> reg;
    {
        StderrCapture cap;
        reg = std::make_unique<WorkspaceRegistry>(corruptPath);
        corruptLog = cap.take();
    }
    QVERIFY(corruptLog.contains(QStringLiteral("event_name=workspace.store.corrupt_degraded")));
    QVERIFY(reg->hasCorruptFileOnDisk() && reg->presets().isEmpty() && !reg->lastDiagnostic().isEmpty());
    QCOMPARE(fileSha256(corruptPath), QCryptographicHash::hash(broken, QCryptographicHash::Sha256));

    QVERIFY(reg->upsertPreset(makePreset(QStringLiteral("recovered"), QStringLiteral("Recovered"))));
    QVERIFY(!reg->hasCorruptFileOnDisk());
    const QString backupPath = corruptPath + QStringLiteral(".corrupt");
    QCOMPARE(fileSha256(backupPath), QCryptographicHash::hash(broken, QCryptographicHash::Sha256));
#ifndef Q_OS_WIN
    const auto bPerms = QFileInfo(backupPath).permissions();
    QVERIFY(bPerms.testFlag(QFileDevice::ReadOwner) && bPerms.testFlag(QFileDevice::WriteOwner));
    QVERIFY(!bPerms.testFlag(QFileDevice::ReadGroup) && !bPerms.testFlag(QFileDevice::ReadOther));
#endif
    const QString wrongVerPath = dir.filePath(QStringLiteral("wrong-version.json"));
    {
        QFile f(wrongVerPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QVERIFY(f.write("{\"version\": 99, \"presets\": [], \"commands\": []}") > 0);
    }
    QVERIFY(loadDocument(wrongVerPath).corrupt);

    const QString bigPath = dir.filePath(QStringLiteral("oversized.json"));
    {
        QFile f(bigPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QByteArray pad(static_cast<qsizetype>(kMaxWorkspacesFileBytes + 64), ' ');
        QCOMPARE(f.write(pad), pad.size());
    }
    QVERIFY(loadDocument(bigPath).corrupt);
}

void WorkspaceStoreTest::testConcurrentWritesAndPostLockRevalidation() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(QStringLiteral("workspaces.json"));
    WorkspaceRegistry regA(wsPath);
    QVERIFY(regA.upsertPreset(makePreset(QStringLiteral("backend-dev"), QStringLiteral("Backend Dev"))));
    WorkspaceRegistry regB(wsPath);
    QVERIFY(regA.upsertPreset(makePreset(QStringLiteral("frontend"), QStringLiteral("Frontend"))));
    QString conflictLog;
    {
        StderrCapture cap;
        QVERIFY(regB.upsertCommand(makeCmd(QStringLiteral("just test"))));
        conflictLog = cap.take();
    }
    QVERIFY(conflictLog.contains(QStringLiteral("event_name=workspace.store.commit")));
    QVERIFY(conflictLog.contains(QStringLiteral("outcome=conflict_revalidated")));
    QVERIFY(conflictLog.contains(QStringLiteral("epoch=1")));
    const WorkspaceLoadResult merged = loadDocument(wsPath);
    QVERIFY(!merged.corrupt && merged.document.presets.size() == 2 && merged.document.commands.size() == 1);

    QVERIFY(regA.upsertCommand(makeCmd(QStringLiteral("just lint"))));
    const uint64_t revBeforeDup = loadDocument(wsPath).document.revision;
    QString err;
    QVERIFY(!regB.upsertCommand(makeCmd(QStringLiteral("  just lint  ")), &err));
    QCOMPARE(loadDocument(wsPath).document.revision, revBeforeDup);

    QVERIFY(regA.deletePreset(QStringLiteral("backend-dev")));
    const uint64_t revAfterDel = loadDocument(wsPath).document.revision;
    QVERIFY(!regB.upsertCommand(makeCmd(QStringLiteral("cargo check"), CommandScope::Preset, QStringLiteral("backend-dev")), &err));
    QCOMPARE(loadDocument(wsPath).document.revision, revAfterDel);

    const QByteArray newlyCorrupt("<<<corrupt-mid-session>>>");
    {
        QFile f(wsPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(f.write(newlyCorrupt), newlyCorrupt.size());
    }
    QVERIFY(!regB.upsertCommand(makeCmd(QStringLiteral("echo blocked")), &err));
    QVERIFY(err.contains(QStringLiteral("corrupt"), Qt::CaseInsensitive));
    QCOMPARE(fileSha256(wsPath), QCryptographicHash::hash(newlyCorrupt, QCryptographicHash::Sha256));
    QVERIFY(!QFileInfo::exists(wsPath + QStringLiteral(".corrupt")));

    WorkspaceRegistry win1(wsPath);
    WorkspaceRegistry win2(wsPath);
    QVERIFY(win1.hasCorruptFileOnDisk() && win2.hasCorruptFileOnDisk());
    QVERIFY(win1.upsertCommand(makeCmd(QStringLiteral("win1-cmd"))));
    const QByteArray backupSha = fileSha256(wsPath + QStringLiteral(".corrupt"));
    QCOMPARE(backupSha, QCryptographicHash::hash(newlyCorrupt, QCryptographicHash::Sha256));
    QVERIFY(win2.upsertCommand(makeCmd(QStringLiteral("win2-cmd"))));
    QCOMPARE(fileSha256(wsPath + QStringLiteral(".corrupt")), backupSha);
    QCOMPARE(loadDocument(wsPath).document.commands.size(), 2);
}

void WorkspaceStoreTest::testWatcherExternalReloadSuppressesSelfLoop() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsPath = dir.filePath(QStringLiteral("workspaces.json"));
    WorkspaceRegistry reg1(wsPath);
    QSignalSpy spy1(&reg1, &WorkspaceRegistry::documentChanged);
    QVERIFY(reg1.upsertCommand(makeCmd(QStringLiteral("local-cmd"))));
    const int afterLocal = spy1.count();
    const uint64_t epochLocal = reg1.reloadEpoch();
    QTest::qWait(350);
    QCOMPARE(spy1.count(), afterLocal);
    QCOMPARE(reg1.reloadEpoch(), epochLocal);

    WorkspaceRegistry reg2(wsPath);
    QVERIFY(reg2.upsertCommand(makeCmd(QStringLiteral("external-cmd"))));
    QTRY_VERIFY_WITH_TIMEOUT(reg1.isCommandSaved(QStringLiteral("external-cmd")), 2000);
    const int afterExternal = spy1.count();
    QTest::qWait(350);
    QCOMPARE(spy1.count(), afterExternal);
}

void WorkspaceStoreTest::testCommandFilterPrivacyEchoOffAndSensitiveCatalog() {
#ifndef Q_OS_WIN
    QVERIFY(isPosixTermiosEchoOffCanonical(static_cast<unsigned long>(ICANON)));
    QVERIFY(!isPosixTermiosEchoOffCanonical(static_cast<unsigned long>(ICANON | ECHO)));
    QVERIFY(!isPosixTermiosEchoOffCanonical(0UL));
#endif
    QCOMPARE(filterCapturedCommand(QStringLiteral("git status"), false, false).reason, CaptureRejectReason::AlternateScreen);
    QCOMPARE(filterCapturedCommand(QStringLiteral("git status"), true, true).reason, CaptureRejectReason::EchoOffCanonical);
    QCOMPARE(filterCapturedCommand(QStringLiteral(" secret-cmd"), true, false).reason, CaptureRejectReason::LeadingWhitespace);
    QCOMPARE(filterCapturedCommand(QStringLiteral("\tsecret-cmd"), true, false).reason, CaptureRejectReason::LeadingWhitespace);
    QCOMPARE(filterCapturedCommand(QStringLiteral("echo \x1b[31m"), true, false).reason, CaptureRejectReason::ControlChars);
    QCOMPARE(filterCapturedCommand(QString(kMaxCapturedCommandBytes + 5, QLatin1Char('x')), true, false).reason, CaptureRejectReason::Oversized);

    const QList<QString> sensitive = {
        QStringLiteral("export API_TOKEN=supersecret123"), QStringLiteral("PGPASSWORD=hunter2 psql -h db.internal"),
        QStringLiteral("psql postgresql://user:pass@db.internal/app"), QStringLiteral("curl -u admin:hunter2 https://example.test"),
        QStringLiteral("curl -H 'Authorization: Bearer tok_abc' https://example.test"),
        QStringLiteral("curl -H 'Authorization: Basic dXNlcjpwYXNz' https://example.test"),
        QStringLiteral("mysql -u root -psecret db"), QStringLiteral("sshpass -p secret ssh user@host"),
        QStringLiteral("echo pw | sudo -S id"), QStringLiteral("https://user:pass@db.internal/resource"),
        QStringLiteral("echo '-----BEGIN RSA PRIVATE KEY-----'"), QStringLiteral("gh auth login --with-token ghp_1234567890abcdef"),
        QStringLiteral("export OPENAI=sk-proj1234567890"), QStringLiteral("echo AKIAIOSFODNN7EXAMPLE"), QStringLiteral("echo xoxb-12345-67890"),
    };
    for (const QString &cmd : sensitive) {
        const auto res = filterCapturedCommand(cmd, true, false);
        QVERIFY2(!res.accepted && res.reason == CaptureRejectReason::SensitivePattern, qPrintable(cmd));
    }
    const QList<QString> safe = {
        QStringLiteral("git status -sb  "), QStringLiteral("psql -p 5432 -h localhost -U postgres mydb"),
        QStringLiteral("cargo test --workspace"), QStringLiteral("curl https://example.test/health"), QStringLiteral("ssh deploy@prod.example.test"),
    };
    for (const QString &cmd : safe) {
        const auto res = filterCapturedCommand(cmd, true, false);
        QVERIFY2(res.accepted && res.normalized == cmd.trimmed(), qPrintable(cmd));
    }
}

QTEST_MAIN(WorkspaceStoreTest)
#include "workspace_store_test.moc"
