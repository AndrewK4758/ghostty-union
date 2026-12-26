#pragma once

#include <QByteArray>
#include <QString>

namespace GhosttyUnionHandoff::Detail {

void logHandoffStoreFailure(const char *reason);
void wipeQString(QString &s) noexcept;
bool ensureSecureParentDir(const QString &filePath, QString &errOut);
bool readStrictPrivateBytes(const QString &path,
                            qint64 maxBytes,
                            bool requireExact0600,
                            QByteArray &outBytes,
                            bool &outMissing,
                            QString &errOut);
bool atomicWrite0600(const QString &path, const QByteArray &bytes, QString &errOut);

} // namespace GhosttyUnionHandoff::Detail
