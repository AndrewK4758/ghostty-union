#include "PairedDevicesWriter.h"
#include "PrivateFileIo.h"
#include "AppConfigMobileParser.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

#include <algorithm>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/PairingUri.h"

#ifndef Q_OS_WIN
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <windows.h>
#include <sddl.h>
#include <vector>
#endif

namespace GhosttyUnionHandoff {

namespace Detail {

constexpr qint64 kMaxRelayEnvBytes = 64LL * 1024LL;

void logHandoffStoreFailure(const char *reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP"
                        << " event_name=handoff.store.commit_failed"
                        << " reason=" << reason << "\n";
}

void wipeQString(QString &s) noexcept {
    if (!s.isEmpty()) {
        ghostty_union::proto::secureZero(s.data(), static_cast<size_t>(s.size()) * sizeof(QChar));
        s.clear();
    }
}

bool ensureSecureParentDir(const QString &filePath, QString &errOut) {
    const QString parent = QFileInfo(filePath).absolutePath();
    if (parent.isEmpty()) {
        errOut = QStringLiteral("Invalid paired-devices directory.");
        return false;
    }
#ifndef Q_OS_WIN
    const QByteArray parentUtf8 = QFile::encodeName(parent);
    struct stat st {};
    if (::lstat(parentUtf8.constData(), &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode) || st.st_uid != ::geteuid()) {
            errOut = QStringLiteral("Config directory is not a trusted owner-owned directory.");
            return false;
        }
        if ((st.st_mode & 0077) != 0 && ::chmod(parentUtf8.constData(), 0700) != 0) {
            errOut = QStringLiteral("Unable to tighten config directory permissions to 0700.");
            return false;
        }
        return true;
    }
    if (!QDir().mkpath(parent)) {
        errOut = QStringLiteral("Unable to create config directory.");
        return false;
    }
    if (::lstat(parentUtf8.constData(), &st) != 0 || S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
        errOut = QStringLiteral("Config directory verification failed.");
        return false;
    }
    ::chmod(parentUtf8.constData(), 0700);
    return true;
#else
    if (!QDir().mkpath(parent)) {
        errOut = QStringLiteral("Unable to create config directory.");
        return false;
    }
    return true;
#endif
}

bool readStrictPrivateBytes(const QString &path,
                            qint64 maxBytes,
                            bool requireExact0600,
                            QByteArray &outBytes,
                            bool &outMissing,
                            QString &errOut) {
    outMissing = false;
    outBytes.clear();
#ifndef Q_OS_WIN
    const QByteArray p = QFile::encodeName(path);
    int flags = O_RDONLY;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    const int fd = ::open(p.constData(), flags);
    if (fd < 0) {
        if (errno == ENOENT) {
            outMissing = true;
            return true;
        }
        errOut = (errno == ELOOP) ? QStringLiteral("Refusing symlinked private file.")
                                  : QStringLiteral("Unable to open private file.");
        return false;
    }
    struct stat st {};
    const bool statOk = (::fstat(fd, &st) == 0);
    if (!statOk || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid()) {
        ::close(fd);
        errOut = QStringLiteral("Private file is not an owner-owned regular file.");
        return false;
    }
    const mode_t mode = st.st_mode & 0777;
    if (requireExact0600 ? (mode != 0600) : ((mode & 0077) != 0)) {
        ::close(fd);
        errOut = QStringLiteral("Private file permissions must be 0600.");
        return false;
    }
    if (st.st_size > maxBytes) {
        ::close(fd);
        errOut = QStringLiteral("Private file exceeds maximum allowed size.");
        return false;
    }
    QByteArray buf;
    buf.reserve(static_cast<int>(std::min<qint64>(st.st_size + 1, maxBytes)));
    char tmp[8192];
    for (;;) {
        const ssize_t n = ::read(fd, tmp, sizeof(tmp));
        if (n > 0) {
            if (buf.size() + n > maxBytes) {
                ghostty_union::proto::secureZero(buf.data(), static_cast<size_t>(buf.size()));
                ::close(fd);
                errOut = QStringLiteral("Private file exceeds maximum allowed size.");
                return false;
            }
            buf.append(tmp, static_cast<qsizetype>(n));
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            ghostty_union::proto::secureZero(buf.data(), static_cast<size_t>(buf.size()));
            ::close(fd);
            errOut = QStringLiteral("Error reading private file.");
            return false;
        }
    }
    ghostty_union::proto::secureZero(tmp, sizeof(tmp));
    ::close(fd);
    outBytes = std::move(buf);
    return true;
#else
    QFileInfo fi(path);
    if (!fi.exists()) {
        outMissing = true;
        return true;
    }
    if (fi.isSymLink() || !fi.isFile() || fi.size() > maxBytes) {
        errOut = QStringLiteral("Private file invalid or oversized.");
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        errOut = QStringLiteral("Unable to open private file.");
        return false;
    }
    outBytes = f.read(maxBytes + 1);
    if (outBytes.size() > maxBytes) {
        outBytes.fill('\0');
        outBytes.clear();
        errOut = QStringLiteral("Private file exceeds maximum allowed size.");
        return false;
    }
    return true;
#endif
}

bool atomicWrite0600(const QString &path, const QByteArray &bytes, QString &errOut) {
#ifndef Q_OS_WIN
    const QByteArray p = QFile::encodeName(path);
    struct stat st {};
    if (::lstat(p.constData(), &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid()) {
            errOut = QStringLiteral("Refusing atomic write to symlink or untrusted target.");
            return false;
        }
    }
#endif
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        errOut = QStringLiteral("Unable to open paired-devices.json for atomic write.");
        return false;
    }
#ifndef Q_OS_WIN
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    if (out.write(bytes) != bytes.size()) {
        out.cancelWriting();
        errOut = QStringLiteral("Short write while saving paired-devices.json.");
        return false;
    }
    if (!out.commit()) {
        errOut = QStringLiteral("Atomic commit failed while saving paired-devices.json.");
        return false;
    }
    return true;
}

} // namespace Detail

namespace {

QString stripMatchingQuotes(QString v) {
    v = v.trimmed();
    if (v.size() >= 2 &&
        ((v.front() == QLatin1Char('"') && v.back() == QLatin1Char('"')) ||
         (v.front() == QLatin1Char('\'') && v.back() == QLatin1Char('\'')))) {
        return v.mid(1, v.size() - 2);
    }
    return v;
}

} // namespace

RelayEnvSecret::~RelayEnvSecret() { wipe(); }
void RelayEnvSecret::wipe() noexcept { admissionKey.clear(); relayUrl.clear(); }

QString resolveDefaultConfigDir() {
#ifdef Q_OS_WIN
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return base.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config/ghostty-union"))
                          : QDir(base).filePath(QStringLiteral("ghostty-union"));
#else
    if (QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME").trimmed(); !xdg.isEmpty()) {
        while (xdg.size() > 1 && xdg.endsWith(QLatin1Char('/'))) xdg.chop(1);
        return xdg + QStringLiteral("/ghostty-union");
    }
    if (QString home = qEnvironmentVariable("HOME").trimmed(); !home.isEmpty()) {
        while (home.size() > 1 && home.endsWith(QLatin1Char('/'))) home.chop(1);
        return home + QStringLiteral("/.config/ghostty-union");
    }
    return QDir::homePath() + QStringLiteral("/.config/ghostty-union");
#endif
}

QString resolvePairedDevicesPath(const QString &overridePath) {
    if (!overridePath.trimmed().isEmpty()) return overridePath.trimmed();
    if (const QString env = qEnvironmentVariable("GHOSTTY_UNION_PAIRED_DEVICES_PATH").trimmed(); !env.isEmpty()) return env;
    return QDir(resolveDefaultConfigDir()).filePath(QStringLiteral("paired-devices.json"));
}

QString resolveRelayEnvPath(const QString &overridePath) {
    if (!overridePath.trimmed().isEmpty()) return overridePath.trimmed();
    if (const QString env = qEnvironmentVariable("GHOSTTY_UNION_RELAY_ENV_PATH").trimmed(); !env.isEmpty()) return env;
    return QDir(resolveDefaultConfigDir()).filePath(QStringLiteral("relay.env"));
}

QString resolveDaemonSocketPath(const QString &overridePath) {
    if (!overridePath.trimmed().isEmpty()) return overridePath.trimmed();
    if (const QString env = qEnvironmentVariable("GHOSTTY_UNION_DAEMON_SOCKET").trimmed(); !env.isEmpty()) return env;
#ifdef Q_OS_WIN
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD needed = 0;
        ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        if (needed > 0) {
            std::vector<quint8> buf(needed);
            if (::GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
                auto *tu = reinterpret_cast<TOKEN_USER *>(buf.data());
                LPSTR sidStr = nullptr;
                if (::ConvertSidToStringSidA(tu->User.Sid, &sidStr) && sidStr) {
                    const QString pipe =
                        QStringLiteral("\\\\.\\pipe\\ghostty-union-") + QString::fromLatin1(sidStr);
                    ::LocalFree(sidStr);
                    ::CloseHandle(token);
                    return pipe;
                }
            }
        }
        ::CloseHandle(token);
    }
    return QStringLiteral("\\\\.\\pipe\\ghostty-union-local");
#else
    if (QString xdg = qEnvironmentVariable("XDG_RUNTIME_DIR").trimmed(); !xdg.isEmpty()) {
        while (xdg.size() > 1 && xdg.endsWith(QLatin1Char('/'))) xdg.chop(1);
        return xdg + QStringLiteral("/ghostty-union/daemon.sock");
    }
    return QStringLiteral("/tmp/gu-%1/daemon.sock").arg(static_cast<qulonglong>(::geteuid()));
#endif
}

RelayEnvLoadResult loadRelayEnvStrict(const QString &overridePath, bool allowLoopbackWs) {
    RelayEnvLoadResult res;
    QByteArray raw;
    if (!Detail::readStrictPrivateBytes(resolveRelayEnvPath(overridePath), Detail::kMaxRelayEnvBytes,
                                        true, raw, res.missing, res.error)) {
        Detail::logHandoffStoreFailure("relay_env_rejected");
        return res;
    }
    if (res.missing) {
        res.error = QStringLiteral("relay.env not found.");
        return res;
    }
    QString prefUrl, fallbackUrl, prefKey, fallbackKey;
    QList<QByteArray> lines = raw.split('\n');
    ghostty_union::proto::secureZero(raw.data(), static_cast<size_t>(raw.size()));
    for (QByteArray &line : lines) {
        QString s = QString::fromUtf8(line).trimmed();
        ghostty_union::proto::secureZero(line.data(), static_cast<size_t>(line.size()));
        if (s.isEmpty() || s.startsWith(QLatin1Char('#'))) { Detail::wipeQString(s); continue; }
        if (s.startsWith(QLatin1String("export "))) s = s.mid(7).trimmed();
        const qsizetype eq = s.indexOf(QLatin1Char('='));
        if (eq <= 0) { Detail::wipeQString(s); continue; }
        const QString k = s.left(eq).trimmed();
        QString v = stripMatchingQuotes(s.mid(eq + 1));
        Detail::wipeQString(s);
        if (k == QLatin1String("GHOSTTY_UNION_RELAY_URL")) prefUrl = v;
        else if (k == QLatin1String("RELAY_URL")) fallbackUrl = v;
        else if (k == QLatin1String("GHOSTTY_UNION_RELAY_ADMISSION_KEY")) prefKey = v;
        else if (k == QLatin1String("RELAY_ADMISSION_KEY")) fallbackKey = v;
        Detail::wipeQString(v);
    }
    const QString chosenUrl = prefUrl.isEmpty() ? fallbackUrl : prefUrl;
    QString chosenKey = prefKey.isEmpty() ? fallbackKey : prefKey;
    Detail::wipeQString(prefKey);
    Detail::wipeQString(fallbackKey);
    std::string keyStd = chosenKey.toStdString();
    Detail::wipeQString(chosenKey);
    auto decoded = ghostty_union::proto::admitKeyFromHex(keyStd);
    ghostty_union::proto::secureZero(keyStd.data(), keyStd.size());
    if (!decoded) {
        Detail::logHandoffStoreFailure("relay_env_invalid_key");
        res.error = QStringLiteral("relay.env admission key must be 64 hex characters.");
        return res;
    }
    if (!chosenUrl.isEmpty() && !GhosttyUnionConfig::Detail::isValidRelayUrl(chosenUrl, allowLoopbackWs)) {
        Detail::logHandoffStoreFailure("relay_env_invalid_url");
        res.error = QStringLiteral("relay.env relay URL is invalid.");
        return res;
    }
    res.secret.relayUrl = chosenUrl;
    res.secret.admissionKey = std::move(decoded.value());
    res.ok = true;
    return res;
}

} // namespace GhosttyUnionHandoff
