#pragma once

#include <QString>
#include <QTemporaryFile>
#include <cstdio>
#ifdef Q_OS_WIN
#include <io.h>
#define GU_TEST_DUP _dup
#define GU_TEST_DUP2 _dup2
#define GU_TEST_CLOSE _close
#define GU_TEST_FILENO _fileno
#else
#include <unistd.h>
#define GU_TEST_DUP ::dup
#define GU_TEST_DUP2 ::dup2
#define GU_TEST_CLOSE ::close
#define GU_TEST_FILENO ::fileno
#endif

namespace GhosttyUnionTest {

struct StderrCapture {
    int saved = -1;
    QTemporaryFile file;
    StderrCapture() {
        if (file.open()) { std::fflush(stderr); saved = GU_TEST_DUP(GU_TEST_FILENO(stderr)); GU_TEST_DUP2(file.handle(), GU_TEST_FILENO(stderr)); }
    }
    ~StderrCapture() { restore(); }
    QString take() { restore(); file.seek(0); return QString::fromUtf8(file.readAll()); }
    void restore() { if (saved >= 0) { std::fflush(stderr); GU_TEST_DUP2(saved, GU_TEST_FILENO(stderr)); GU_TEST_CLOSE(saved); saved = -1; } }
};

template <typename Fn>
inline QString captureStderr(Fn &&fn) { StderrCapture cap; fn(); return cap.take(); }

} // namespace GhosttyUnionTest
