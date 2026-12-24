#include "TerminalBackend.h"

#include <utility>

namespace GhosttyUnionHandoff {

LocalEmbeddedBackend::LocalEmbeddedBackend(Callbacks callbacks, QObject *parent)
    : TerminalBackend(parent), m_cb(std::move(callbacks)) {}

bool LocalEmbeddedBackend::start(const ShellLaunchPlan & /*plan*/,
                                 const QString & /*paneId*/,
                                 const QString & /*historyPath*/,
                                 uint16_t /*cols*/,
                                 uint16_t /*rows*/) {
    return isActive();
}

void LocalEmbeddedBackend::stop(bool /*detachOnly*/) {
    if (m_cb.stop) {
        m_cb.stop();
    }
}

bool LocalEmbeddedBackend::isActive() const noexcept {
    return m_cb.isActive && m_cb.isActive();
}

void LocalEmbeddedBackend::writeBytes(const uint8_t *data, size_t len) {
    if (m_cb.writeBytes) {
        m_cb.writeBytes(data, len);
    }
}

void LocalEmbeddedBackend::resize(uint16_t /*cols*/,
                                  uint16_t /*rows*/,
                                  uint32_t /*xpixel*/,
                                  uint32_t /*ypixel*/) {
    // Embedded PTY resizing remains driven by TerminalWidget::resizeTerminalToWidget().
}

QString LocalEmbeddedBackend::foregroundCwd() const {
    return m_cb.foregroundCwd ? m_cb.foregroundCwd() : QString();
}

bool LocalEmbeddedBackend::isEchoOffCanonical() const {
    return m_cb.isEchoOffCanonical ? m_cb.isEchoOffCanonical() : false;
}

} // namespace GhosttyUnionHandoff
