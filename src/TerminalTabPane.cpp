#include "TerminalTabPane.h"
#include "MobileHandoffController.h"
#if GHOSTTY_UNION_HAS_HANDOFF
#include "DaemonBackedSession.h"
#endif
#include "ShellLauncher.h"
#include "TerminalWidget.h"
#include "Theme.h"
#include "WorkspaceRegistry.h"

#include <QDir>
#include <QEasingCurve>
#include <QLayout>
#include <QLinearGradient>
#include <QPainter>
#include <QResizeEvent>
#include <QSplitter>
#include <QTextStream>
#include <QTimer>
#include <QUuid>
#include <QVariantAnimation>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace {

TerminalWidget *firstTerminalIn(QWidget *node) {
    if (auto *term = qobject_cast<TerminalWidget *>(node)) {
        return term;
    }
    if (auto *splitter = qobject_cast<QSplitter *>(node)) {
        for (int i = 0; i < splitter->count(); ++i) {
            if (TerminalWidget *found = firstTerminalIn(splitter->widget(i))) {
                return found;
            }
        }
    }
    return nullptr;
}

TerminalWidget *lastTerminalIn(QWidget *node) {
    if (auto *term = qobject_cast<TerminalWidget *>(node)) {
        return term;
    }
    if (auto *splitter = qobject_cast<QSplitter *>(node)) {
        for (int i = splitter->count() - 1; i >= 0; --i) {
            if (TerminalWidget *found = lastTerminalIn(splitter->widget(i))) {
                return found;
            }
        }
    }
    return nullptr;
}

void equalizeSplitterRecursive(QSplitter *splitter) {
    if (!splitter) {
        return;
    }
    for (int i = 0; i < splitter->count(); ++i) {
        if (auto *sub = qobject_cast<QSplitter *>(splitter->widget(i))) {
            equalizeSplitterRecursive(sub);
        }
    }
    const int n = splitter->count();
    if (n > 1) {
        int total = (splitter->orientation() == Qt::Horizontal) ? splitter->width() : splitter->height();
        if (total <= 0) {
            for (int sz : splitter->sizes()) {
                total += sz;
            }
        }
        const int eq = std::max(80, total / n);
        QList<int> sizes;
        sizes.reserve(n);
        for (int i = 0; i < n; ++i) {
            sizes.append(eq);
        }
        splitter->setSizes(sizes);
    }
}

} // namespace

class TerminalTabPane::DropOverlayWidget final : public QWidget {
public:
    explicit DropOverlayWidget(QWidget *parent)
        : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        hide();

        m_fadeAnim = new QVariantAnimation(this);
        m_fadeAnim->setDuration(130);
        m_fadeAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_fadeAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_fadeProgress = v.toReal();
            update();
        });
    }

    void setPreview(const QRect &previewRect, const QString &label) {
        if (m_previewRect == previewRect && m_label == label && isVisible()) {
            return;
        }
        const bool wasVisible = isVisible();
        m_previewRect = previewRect;
        m_label = label;
        raise();
        show();
        if (!wasVisible) {
            m_fadeProgress = 0.0;
            m_fadeAnim->stop();
            m_fadeAnim->setStartValue(0.0);
            m_fadeAnim->setEndValue(1.0);
            m_fadeAnim->start();
        }
        update();
    }

    void clearPreview() {
        m_fadeAnim->stop();
        m_fadeProgress = 0.0;
        m_previewRect = QRect();
        m_label.clear();
        hide();
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override {
        if (!m_previewRect.isValid() || m_previewRect.isEmpty()) {
            return;
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal t = std::clamp(m_fadeProgress, 0.25, 1.0);
        p.setOpacity(t);

        const QRectF r = QRectF(m_previewRect).adjusted(2.0, 2.0, -2.0, -2.0);
        QLinearGradient fillGrad(r.topLeft(), r.bottomRight());
        fillGrad.setColorAt(0.0, QColor(255, 211, 0, 56));
        fillGrad.setColorAt(0.6, QColor(255, 152, 0, 40));
        fillGrad.setColorAt(1.0, QColor(255, 61, 0, 30));

        QLinearGradient borderGrad(r.topLeft(), r.bottomRight());
        borderGrad.setColorAt(0.0, QColor(GhosttyUnionTheme::kGoldHex));
        borderGrad.setColorAt(1.0, QColor(GhosttyUnionTheme::kAmberHex));

        p.setPen(QPen(borderGrad, 2.0));
        p.setBrush(fillGrad);
        p.drawRoundedRect(r, 9.0, 9.0);

        if (!m_label.isEmpty()) {
            const QFontMetrics fm(font());
            constexpr int padX = 12;
            constexpr int padY = 6;
            const int bw = std::min(std::max(68, m_previewRect.width() - 16),
                                    fm.horizontalAdvance(m_label) + 2 * padX);
            const int bh = fm.height() + 2 * padY;
            const QPoint c = m_previewRect.center();
            const QRectF badge(c.x() - bw * 0.5, c.y() - bh * 0.5, bw, bh);

            QLinearGradient badgeBg(badge.topLeft(), badge.bottomLeft());
            badgeBg.setColorAt(0.0, QColor(0x2B, 0x29, 0x34, 245));
            badgeBg.setColorAt(1.0, QColor(0x1B, 0x1A, 0x22, 248));
            p.setPen(QPen(QColor(GhosttyUnionTheme::kGoldHex), 1.2));
            p.setBrush(badgeBg);
            p.drawRoundedRect(badge, 7.0, 7.0);

            p.setPen(QColor(GhosttyUnionTheme::kGoldHex));
            p.drawText(badge, Qt::AlignCenter, m_label);
        }
    }

private:
    QRect m_previewRect;
    QString m_label;
    QVariantAnimation *m_fadeAnim = nullptr;
    qreal m_fadeProgress = 1.0;
};

TerminalTabPane::TerminalTabPane(const QString &workingDirectory,
                                 QWidget *parent,
                                 const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile,
                                 const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                                 GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                                 GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QWidget(parent),
      m_tabId(QUuid::createUuid().toString(QUuid::WithoutBraces).toLower()),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_workspaceRegistry(workspaceRegistry),
      m_handoffController(handoffController) {
    m_themeId = m_config->theme.name;
    initLayout(createTerminal(workingDirectory, {}, shellProfile));
}

TerminalTabPane::TerminalTabPane(TerminalWidget *adoptedTerminal,
                                 QWidget *parent,
                                 const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                                 GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                                 GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QWidget(parent),
      m_tabId(QUuid::createUuid().toString(QUuid::WithoutBraces).toLower()),
      m_config(config ? config
                      : (adoptedTerminal && adoptedTerminal->activeConfig()
                             ? adoptedTerminal->activeConfig()
                             : GhosttyUnionConfig::AppConfig::defaults())),
      m_workspaceRegistry(workspaceRegistry),
      m_handoffController(handoffController) {
    m_themeId = m_config->theme.name;
    TerminalWidget *first = adoptedTerminal ? adoptedTerminal : createTerminal({});
    if (adoptedTerminal) {
        if (m_workspaceRegistry) {
            adoptedTerminal->setWorkspaceRegistry(m_workspaceRegistry.data());
        }
        if (m_handoffController) {
            adoptedTerminal->setHandoffController(m_handoffController.data());
        }
        wireTerminal(adoptedTerminal);
    }
    initLayout(first);
}

TerminalTabPane::TerminalTabPane(const GhosttyUnionSession::SessionTabState &sessionState,
                                 GhosttyUnionTheme::TerminalThemeId themeId,
                                 QWidget *parent,
                                 const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                                 GhosttyUnionWorkspace::WorkspaceRegistry *workspaceRegistry,
                                 const QString &presetId,
                                 const QList<QString> &leafLabels,
                                 QStringList *fallbackDiagnosticsOut,
                                 GhosttyUnionHandoff::MobileHandoffController *handoffController)
    : QWidget(parent),
      m_tabId(QUuid::createUuid().toString(QUuid::WithoutBraces).toLower()),
      m_customTitle(sessionState.customTitle.trimmed()),
      m_themeId(themeId),
      m_config(config ? config : GhosttyUnionConfig::AppConfig::defaults()),
      m_workspaceRegistry(workspaceRegistry),
      m_handoffController(handoffController) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    const QString splitterCss = QStringLiteral(
        "QSplitter::handle { background: %1; }"
        "QSplitter::handle:hover { background: %2; }")
        .arg(QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
             QString::fromLatin1(GhosttyUnionTheme::kGoldHex));

    auto configureSplitter = [&splitterCss](QSplitter *splitter) {
        splitter->setHandleWidth(2);
        splitter->setChildrenCollapsible(false);
        splitter->setFocusPolicy(Qt::NoFocus);
        splitter->setStyleSheet(splitterCss);
    };

    m_rootSplitter = new QSplitter(Qt::Horizontal, this);
    configureSplitter(m_rootSplitter);
    layout->addWidget(m_rootSplitter);

    TerminalWidget *firstTerminal = nullptr;
    TerminalWidget *restoredActive = nullptr;
    QList<std::pair<QPointer<QSplitter>, QList<double>>> pendingRatios;

    auto applyRatios = [](QSplitter *splitter, const QList<double> &ratios) {
        if (!splitter || splitter->count() <= 1 || ratios.size() != splitter->count()) {
            return;
        }
        const int dim = (splitter->orientation() == Qt::Horizontal) ? splitter->width() : splitter->height();
        const int span = (dim > splitter->count() * 40) ? dim : 10000;
        QList<int> sizes;
        sizes.reserve(ratios.size());
        for (double r : ratios) {
            sizes.append(std::max(1, static_cast<int>(std::lround(span * r))));
        }
        splitter->setSizes(sizes);
    };

    const GhosttyUnionShell::ShellCatalog restoreCatalog = GhosttyUnionShell::discoverProfiles(
        GhosttyUnionConfig::buildShellDiscoveryContext(*m_config));
    int leafIdx = 0;
    auto createRestoredTerminal = [&](const GhosttyUnionSession::SessionSplitNode &leaf) -> TerminalWidget * {
        const auto resolved = GhosttyUnionShell::resolveProfileForRestore(
            leaf.shellProfileId, leaf.shellProgram, leaf.shellArgs, restoreCatalog);
        if (resolved.usedFallback && fallbackDiagnosticsOut && !resolved.diagnostic.isEmpty()) {
            fallbackDiagnosticsOut->append(resolved.diagnostic);
        }
        const auto cwdRes = GhosttyUnionShell::resolveRestoredCwdWithDiagnostic(resolved.profile, leaf.cwd);
        if (cwdRes.usedFallback && fallbackDiagnosticsOut && !cwdRes.diagnostic.isEmpty()) {
            fallbackDiagnosticsOut->append(cwdRes.diagnostic);
        }
        TerminalWidget *term = createTerminal(cwdRes.path, leaf.paneId, resolved.profile);
        const QString label = (leafIdx < leafLabels.size()) ? leafLabels[leafIdx] : QString();
        ++leafIdx;
        if (!presetId.isEmpty() || !label.isEmpty()) {
            term->setPresetMetadata(presetId, label);
        }
        return term;
    };

    std::function<void(QSplitter *, const GhosttyUnionSession::SessionSplitNode &)> buildSplitChildren;
    buildSplitChildren = [&](QSplitter *targetSplitter, const GhosttyUnionSession::SessionSplitNode &splitNode) {
        targetSplitter->setOrientation(splitNode.orientation);
        for (const GhosttyUnionSession::SessionSplitNode &child : splitNode.children) {
            if (child.type == GhosttyUnionSession::SessionSplitNode::Type::Terminal) {
                TerminalWidget *term = createRestoredTerminal(child);
                targetSplitter->addWidget(term);
                term->show();
                if (!firstTerminal) {
                    firstTerminal = term;
                }
                if (child.active && !restoredActive) {
                    restoredActive = term;
                }
            } else if (!child.children.isEmpty()) {
                auto *nested = new QSplitter(child.orientation, targetSplitter);
                configureSplitter(nested);
                targetSplitter->addWidget(nested);
                buildSplitChildren(nested, child);
                nested->show();
            }
        }
        if (targetSplitter->count() > 1 && splitNode.ratios.size() == targetSplitter->count()) {
            pendingRatios.append({QPointer<QSplitter>(targetSplitter), splitNode.ratios});
        }
    };

    m_suppressFocusTracking = true;
    if (sessionState.root.type == GhosttyUnionSession::SessionSplitNode::Type::Split &&
        !sessionState.root.children.isEmpty()) {
        buildSplitChildren(m_rootSplitter, sessionState.root);
    } else {
        TerminalWidget *term = createRestoredTerminal(sessionState.root);
        m_rootSplitter->addWidget(term);
        term->show();
        firstTerminal = term;
        restoredActive = term;
    }

    if (!firstTerminal) {
        TerminalWidget *fallback = createTerminal(QDir::homePath());
        m_rootSplitter->addWidget(fallback);
        fallback->show();
        firstTerminal = fallback;
        restoredActive = fallback;
    }
    m_suppressFocusTracking = false;

    for (const auto &[splitterPtr, ratios] : pendingRatios) {
        applyRatios(splitterPtr.data(), ratios);
    }
    if (!pendingRatios.isEmpty()) {
        QTimer::singleShot(0, this, [pendingRatios, applyRatios]() {
            for (const auto &[splitterPtr, ratios] : pendingRatios) {
                applyRatios(splitterPtr.data(), ratios);
            }
        });
    }

    m_dropOverlay = new DropOverlayWidget(this);
    m_dropOverlay->setGeometry(rect());

    m_active = restoredActive ? restoredActive : firstTerminal;
    recordFocusedTerminal(m_active);
    updateSplitDimming();

    if (sessionState.zoomed && terminalCount() > 1) {
        m_preZoomRatios.clear();
        for (const auto &[splitterPtr, ratios] : pendingRatios) {
            if (splitterPtr && ratios.size() > 1) {
                m_preZoomRatios.append({splitterPtr, ratios});
            }
        }
        m_zoomed = true;
        setSplitTreeVisibility(m_rootSplitter, false);
    }
}

void TerminalTabPane::fillLeafShellProfile(const TerminalWidget *term,
                                           QString &profileIdOut,
                                           QString &programOut,
                                           QStringList &argsOut) {
    const auto &prof = term->shellProfile();
    profileIdOut = prof.id;
    if (!prof.builtIn || prof.id.startsWith(QStringLiteral("adhoc:"))) {
        programOut = prof.program;
        if (prof.kind == GhosttyUnionShell::ShellKind::WindowsWsl && !prof.wslDistro.isEmpty()) {
            argsOut = QStringList{QStringLiteral("-d"), prof.wslDistro} + prof.args;
        } else {
            argsOut = prof.args;
        }
    }
}

void TerminalTabPane::snapshotPreZoomRatios() {
    m_preZoomRatios.clear();
    if (!m_rootSplitter) return;
    std::function<void(QWidget *)> walk = [&](QWidget *node) {
        auto *splitter = qobject_cast<QSplitter *>(node);
        if (!splitter) return;
        const int count = splitter->count();
        if (count > 1) {
            const QList<int> sizes = splitter->sizes();
            double sum = 0.0;
            bool ok = (sizes.size() == count);
            if (ok) {
                for (int s : sizes) {
                    if (s <= 0) { ok = false; break; }
                    sum += static_cast<double>(s);
                }
            }
            if (ok && std::isfinite(sum) && sum > 0.0) {
                QList<double> ratios;
                ratios.reserve(count);
                for (int s : sizes) ratios.append(static_cast<double>(s) / sum);
                m_preZoomRatios.append({QPointer<QSplitter>(splitter), std::move(ratios)});
            }
        }
        for (int i = 0; i < count; ++i) walk(splitter->widget(i));
    };
    walk(m_rootSplitter);
}

void TerminalTabPane::clearPreZoomRatios() {
    m_preZoomRatios.clear();
}

GhosttyUnionWorkspace::WorkspaceTabCapture TerminalTabPane::captureWorkspaceTabSpec() const {
    using namespace GhosttyUnionWorkspace;
    WorkspaceTabCapture cap;
    cap.spec.title = m_customTitle.trimmed();
    cap.spec.zoomed = m_zoomed;
    if (m_active && !m_active->title().isEmpty()) {
        cap.liveTitleHint = m_active->title();
    } else if (m_active) {
        cap.liveTitleHint = m_active->shellProfile().fallbackTitle();
    } else {
        cap.liveTitleHint = QStringLiteral("shell");
    }

    auto lookupPreZoom = [&](const QSplitter *sp, int count, QList<double> &out) -> bool {
        for (const PreZoomSplitterEntry &e : m_preZoomRatios) {
            if (e.splitter.data() != sp || e.ratios.size() != count) continue;
            double sum = 0.0;
            for (double r : e.ratios) {
                if (!std::isfinite(r) || r <= 0.0) return false;
                sum += r;
            }
            if (!std::isfinite(sum) || sum <= 0.0) return false;
            out.clear();
            out.reserve(count);
            for (double r : e.ratios) {
                const double norm = r / sum;
                if (!std::isfinite(norm) || norm <= 0.0) return false;
                out.append(norm);
            }
            return true;
        }
        return false;
    };

    std::function<WorkspaceSplitNode(const QWidget *)> captureNode;
    captureNode = [&](const QWidget *widget) -> WorkspaceSplitNode {
        if (const auto *term = qobject_cast<const TerminalWidget *>(widget)) {
            WorkspaceSplitNode leaf;
            leaf.type = WorkspaceSplitNode::Type::Pane;
            leaf.pane.label = term->paneLabel().trimmed();
            leaf.pane.cwd = term->liveWorkingDirectory();
            leaf.pane.active = (term == m_active);
            fillLeafShellProfile(term, leaf.pane.shellProfileId, leaf.pane.shellProgram, leaf.pane.shellArgs);
            return leaf;
        }
        if (const auto *splitter = qobject_cast<const QSplitter *>(widget)) {
            if (splitter->count() == 1) return captureNode(splitter->widget(0));
            const int count = splitter->count();
            WorkspaceSplitNode node;
            node.type = WorkspaceSplitNode::Type::Split;
            node.orientation = splitter->orientation();
            bool filled = false;
            if (m_zoomed) {
                filled = lookupPreZoom(splitter, count, node.ratios);
                if (!filled) {
                    QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                                        << " event_name=workspace.capture.prezoom_cache_invalid"
                                        << " branch=fallback_equal count=" << count << "\n";
                }
            } else {
                const QList<int> sizes = splitter->sizes();
                double sum = 0.0;
                bool ok = (sizes.size() == count);
                if (ok) {
                    for (int s : sizes) {
                        if (s <= 0) { ok = false; break; }
                        sum += static_cast<double>(s);
                    }
                }
                if (ok && std::isfinite(sum) && sum > 0.0) {
                    node.ratios.reserve(count);
                    for (int s : sizes) node.ratios.append(static_cast<double>(s) / sum);
                    filled = true;
                }
            }
            if (!filled) {
                node.ratios.assign(count, 1.0 / static_cast<double>(std::max(1, count)));
            }
            node.children.reserve(count);
            for (int i = 0; i < count; ++i) node.children.append(captureNode(splitter->widget(i)));
            return node;
        }
        WorkspaceSplitNode fallback;
        fallback.type = WorkspaceSplitNode::Type::Pane;
        fallback.pane.cwd = currentWorkingDirectory();
        fallback.pane.active = true;
        return fallback;
    };

    if (m_rootSplitter && m_rootSplitter->count() > 0) {
        cap.spec.root = captureNode(m_rootSplitter);
    } else {
        cap.spec.root.type = WorkspaceSplitNode::Type::Pane;
        cap.spec.root.pane.cwd = currentWorkingDirectory();
        cap.spec.root.pane.active = true;
    }
    return cap;
}

GhosttyUnionSession::SessionTabState TerminalTabPane::captureSessionState() const {
    GhosttyUnionSession::SessionTabState state;
    state.customTitle = m_customTitle;
    state.zoomed = m_zoomed;

    std::function<GhosttyUnionSession::SessionSplitNode(const QWidget *)> captureNode;
    captureNode = [&](const QWidget *widget) -> GhosttyUnionSession::SessionSplitNode {
        if (const auto *term = qobject_cast<const TerminalWidget *>(widget)) {
            GhosttyUnionSession::SessionSplitNode leaf;
            leaf.type = GhosttyUnionSession::SessionSplitNode::Type::Terminal;
            leaf.cwd = term->liveWorkingDirectory();
            leaf.active = (term == m_active);
            leaf.paneId = term->paneId();
            fillLeafShellProfile(term, leaf.shellProfileId, leaf.shellProgram, leaf.shellArgs);
            return leaf;
        }
        if (const auto *splitter = qobject_cast<const QSplitter *>(widget)) {
            if (splitter->count() == 1) {
                return captureNode(splitter->widget(0));
            }
            GhosttyUnionSession::SessionSplitNode node;
            node.type = GhosttyUnionSession::SessionSplitNode::Type::Split;
            node.orientation = splitter->orientation();

            const QList<int> sizes = splitter->sizes();
            double sum = 0.0;
            bool allPositive = (!m_zoomed && sizes.size() == splitter->count());
            if (allPositive) {
                for (int s : sizes) {
                    if (s <= 0) {
                        allPositive = false;
                        break;
                    }
                    sum += static_cast<double>(s);
                }
            }

            const int count = splitter->count();
            node.ratios.reserve(count);
            node.children.reserve(count);
            for (int i = 0; i < count; ++i) {
                if (allPositive && sum > 0.0) {
                    node.ratios.append(static_cast<double>(sizes[i]) / sum);
                } else {
                    node.ratios.append(1.0 / static_cast<double>(std::max(1, count)));
                }
                node.children.append(captureNode(splitter->widget(i)));
            }
            return node;
        }
        GhosttyUnionSession::SessionSplitNode fallback;
        fallback.type = GhosttyUnionSession::SessionSplitNode::Type::Terminal;
        fallback.cwd = currentWorkingDirectory();
        fallback.active = true;
        return fallback;
    };

    if (m_rootSplitter && m_rootSplitter->count() > 0) {
        state.root = captureNode(m_rootSplitter);
    } else {
        state.root.type = GhosttyUnionSession::SessionSplitNode::Type::Terminal;
        state.root.cwd = currentWorkingDirectory();
        state.root.active = true;
    }
    return state;
}

void TerminalTabPane::initLayout(TerminalWidget *firstTerminal) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_rootSplitter = new QSplitter(Qt::Horizontal, this);
    m_rootSplitter->setHandleWidth(2);
    m_rootSplitter->setChildrenCollapsible(false);
    m_rootSplitter->setFocusPolicy(Qt::NoFocus);
    m_rootSplitter->setStyleSheet(
        QStringLiteral(
            "QSplitter::handle { background: %1; }"
            "QSplitter::handle:hover { background: %2; }")
            .arg(QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
                 QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));
    layout->addWidget(m_rootSplitter);

    m_rootSplitter->addWidget(firstTerminal);
    firstTerminal->show();

    m_dropOverlay = new DropOverlayWidget(this);
    m_dropOverlay->setGeometry(rect());

    m_active = firstTerminal;
    recordFocusedTerminal(firstTerminal);
    updateSplitDimming();
}

void TerminalTabPane::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (m_dropOverlay) {
        m_dropOverlay->setGeometry(rect());
    }
}

TerminalWidget *TerminalTabPane::createTerminal(
    const QString &cwd,
    const QString &paneId,
    const std::optional<GhosttyUnionShell::ShellProfile> &shellProfile) {
    auto *term = new TerminalWidget(cwd, this, /*startShell=*/true, paneId, shellProfile, m_config);
    if (m_customPalette.has_value()) {
        term->setCustomTerminalTheme(m_customThemeName, *m_customPalette);
    } else {
        term->setTerminalTheme(m_themeId);
    }
    term->setBroadcastActive(m_broadcastInput);
    if (m_workspaceRegistry) {
        term->setWorkspaceRegistry(m_workspaceRegistry.data());
    }
    if (m_handoffController) {
        term->setHandoffController(m_handoffController.data());
#if GHOSTTY_UNION_HAS_HANDOFF
        if (m_handoffController->isDaemonEnabled() && GhosttyUnionHandoff::MobileHandoffController::isCompiledWithHandoff()) {
            if (auto *session = m_handoffController->createSession(term->paneId(), term)) {
                term->attachDaemonBackend(session);
            }
        }
#endif
    }
    wireTerminal(term);
    return term;
}

void TerminalTabPane::setHandoffController(GhosttyUnionHandoff::MobileHandoffController *controller) {
    m_handoffController = controller;
    if (!m_rootSplitter) return;
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *t : terms) {
        if (t) t->setHandoffController(controller);
    }
}

bool TerminalTabPane::hasMobileLeasedTerminal() const {
    if (!m_rootSplitter) return false;
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (const TerminalWidget *t : terms) {
        if (t && t->isMobileLeased()) return true;
    }
    return false;
}

bool TerminalTabPane::hasDaemonBackedTerminal() const {
    if (!m_rootSplitter) return false;
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (const TerminalWidget *t : terms) {
        if (t && t->isDaemonBacked()) return true;
    }
    return false;
}

void TerminalTabPane::detachAllDaemonTerminals() {
    if (!m_rootSplitter) return;
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *t : terms) {
        if (t && t->isDaemonBacked()) t->detachForWindowClose();
    }
}

void TerminalTabPane::terminateAllLeasedTerminals() {
    if (!m_rootSplitter) return;
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *t : terms) {
        if (t && t->isDaemonBacked()) t->setTerminateOnDestroy();
    }
}

void TerminalTabPane::detachActiveDaemonTerminal() {
    if (!m_active) return;
    m_active->detachForWindowClose();
    removeTerminalWidget(m_active, true);
}

void TerminalTabPane::terminateActiveDaemonTerminal() {
    if (!m_active) return;
    m_active->setTerminateOnDestroy();
    removeTerminalWidget(m_active, true);
}

QSet<QString> TerminalTabPane::livePaneIds() const {
    QSet<QString> ids;
    if (!m_rootSplitter) {
        return ids;
    }
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (const TerminalWidget *term : terms) {
        if (term && !term->paneId().isEmpty()) {
            ids.insert(term->paneId());
        }
    }
    return ids;
}

void TerminalTabPane::setPreserveHistoryOnDestroy(bool preserve) {
    if (!m_rootSplitter) {
        return;
    }
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *term : terms) {
        if (term) {
            term->setPreserveHistoryOnDestroy(preserve);
        }
    }
}

void TerminalTabPane::applyConfig(const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config) {
    m_config = config ? config : GhosttyUnionConfig::AppConfig::defaults();
    if (!m_rootSplitter) {
        return;
    }
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *term : terms) {
        if (term) {
            term->applyConfig(m_config, false);
        }
    }
}

void TerminalTabPane::setTerminalTheme(GhosttyUnionTheme::TerminalThemeId id) {
    m_themeId = id;
    m_customThemeName.clear();
    m_customPalette.reset();
    if (!m_rootSplitter) {
        return;
    }
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *term : terms) {
        if (term) {
            term->setTerminalTheme(id);
        }
    }
}

void TerminalTabPane::setCustomTerminalTheme(const QString &name,
                                             const GhosttyUnionTheme::TerminalPalette &palette) {
    m_customThemeName = name;
    m_customPalette = palette;
    if (!m_rootSplitter) {
        return;
    }
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *term : terms) {
        if (term) {
            term->setCustomTerminalTheme(name, palette);
        }
    }
}

void TerminalTabPane::syncBroadcastState() const {
    if (!m_rootSplitter) {
        return;
    }
    QList<TerminalWidget *> terms;
    collectTerminals(m_rootSplitter, terms);
    for (TerminalWidget *term : terms) {
        if (term) {
            term->setBroadcastActive(m_broadcastInput);
        }
    }
}

void TerminalTabPane::setBroadcastInputEnabled(bool enabled) {
    if (m_broadcastInput == enabled) {
        return;
    }
    m_broadcastInput = enabled;
    syncBroadcastState();
    Q_EMIT broadcastInputChanged(m_broadcastInput);
}

void TerminalTabPane::toggleBroadcastInput() {
    setBroadcastInputEnabled(!m_broadcastInput);
}

void TerminalTabPane::wireTerminal(TerminalWidget *term) {
    connect(term, &TerminalWidget::focused, this, [this](TerminalWidget *w) {
        if (m_suppressFocusTracking || !w) {
            return;
        }
        m_active = w;
        recordFocusedTerminal(w);
        updateSplitDimming();
        Q_EMIT titleChanged(title());
    });
    connect(term, &TerminalWidget::titleChanged, this, [this, term](const QString &) {
        if (m_active == term) {
            Q_EMIT titleChanged(title());
        }
    });
    connect(term, &TerminalWidget::exited, this, [this](TerminalWidget *w, int /*code*/) {
        removeTerminalWidget(w, true);
    });
    connect(term, &TerminalWidget::splitRequested, this, [this, term](Qt::Orientation orient) {
        m_active = term;
        splitActive(orient);
    });
    connect(term, &TerminalWidget::splitWithProfileRequested, this,
            [this, term](Qt::Orientation orient, const GhosttyUnionShell::ShellProfile &profile) {
                m_active = term;
                splitActive(orient, profile);
            });
    connect(term, &TerminalWidget::splitDragMoved, this, &TerminalTabPane::onSplitDragMoved);
    connect(term, &TerminalWidget::splitDragReleased, this, &TerminalTabPane::onSplitDragReleased);
    connect(term, &TerminalWidget::splitDragCancelled, this, [this](TerminalWidget *) {
        clearDropOverlay();
    });
    connect(term, &TerminalWidget::moveSplitRequested, this, [this, term](int dx, int dy) {
        m_active = term;
        moveSplit(dx, dy);
    });
    connect(term, &TerminalWidget::rotateSplitRequested, this, [this, term]() {
        m_active = term;
        rotateSplitOrientation();
    });
    connect(term, &TerminalWidget::equalizeSplitsRequested, this, [this]() {
        equalizeSplits();
    });
    connect(term, &TerminalWidget::moveToNewTabRequested, this, [this, term]() {
        detachTerminalToNewTab(term);
    });
    connect(term, &TerminalWidget::renameTabRequested, this, [this]() {
        Q_EMIT renameTabRequested(this);
    });
    connect(term, &TerminalWidget::terminalThemeRequested, this, &TerminalTabPane::terminalThemeRequested);
    connect(term, &TerminalWidget::customTerminalThemeRequested,
            this, &TerminalTabPane::customTerminalThemeRequested);
    connect(term, &TerminalWidget::broadcastInputToggleRequested,
            this, &TerminalTabPane::toggleBroadcastInput);
    connect(term, &TerminalWidget::userInputProduced, this, [this, term](const QByteArray &bytes) {
        if (!m_broadcastInput || term != m_active || bytes.isEmpty()) {
            return;
        }
        for (TerminalWidget *other : terminals()) {
            if (other && other != term) {
                other->sendBroadcastBytes(bytes);
            }
        }
    });
    connect(term, &TerminalWidget::checkForUpdatesRequested, this, &TerminalTabPane::checkForUpdatesRequested);
    connect(term, &TerminalWidget::openConfigRequested, this, &TerminalTabPane::openConfigRequested);
    connect(term, &TerminalWidget::reloadConfigRequested, this, &TerminalTabPane::reloadConfigRequested);
    connect(term, &TerminalWidget::copyConfigPathRequested, this, &TerminalTabPane::copyConfigPathRequested);
    connect(term, &TerminalWidget::openHelpGuideRequested, this, &TerminalTabPane::openHelpGuideRequested);
    connect(term, &TerminalWidget::dockHelpGuideRequested, this, &TerminalTabPane::dockHelpGuideRequested);
    connect(term, &TerminalWidget::manageSavedCommandsRequested,
            this, &TerminalTabPane::manageSavedCommandsRequested);
    connect(term, &TerminalWidget::commandInsertionBlocked,
            this, &TerminalTabPane::commandInsertionBlocked);
    connect(term, &TerminalWidget::pairMobileRequested,
            this, &TerminalTabPane::pairMobileRequested);
    connect(term, &TerminalWidget::sendToMobileRequested,
            this, &TerminalTabPane::sendToMobileRequested);
}

void TerminalTabPane::recordFocusedTerminal(TerminalWidget *term) {
    if (!term) {
        return;
    }
    const auto removed = std::ranges::remove_if(
        m_focusHistory,
        [term](const QPointer<TerminalWidget> &p) { return p.isNull() || p.data() == term; });
    m_focusHistory.erase(removed.begin(), removed.end());
    m_focusHistory.prepend(QPointer<TerminalWidget>(term));
}

void TerminalTabPane::activateTerminal(TerminalWidget *term) {
    if (!term) {
        return;
    }
    m_active = term;
    recordFocusedTerminal(term);
    updateSplitDimming();
    term->show();
    term->setFocus(Qt::OtherFocusReason);
    Q_EMIT titleChanged(title());

    const QPointer<TerminalWidget> guard(term);
    QTimer::singleShot(0, this, [this, guard]() {
        if (guard && m_active == guard && isVisible() && guard->isVisible() && !guard->hasFocus()) {
            guard->setFocus(Qt::OtherFocusReason);
        }
    });
}

QString TerminalTabPane::title() const {
    if (!m_customTitle.isEmpty()) {
        return m_customTitle;
    }
    if (m_active && !m_active->title().isEmpty()) {
        return m_active->title();
    }
    if (m_active) {
        return m_active->shellProfile().fallbackTitle();
    }
    return QStringLiteral("shell");
}

std::optional<GhosttyUnionShell::ShellProfile> TerminalTabPane::activeShellProfile() const {
    if (!m_active) {
        return std::nullopt;
    }
    return m_active->shellProfile();
}

bool TerminalTabPane::switchActiveShellProfile(const GhosttyUnionShell::ShellProfile &profile) {
    if (!m_active) {
        return false;
    }
    const bool ok = m_active->switchShellProfile(profile);
    Q_EMIT titleChanged(title());
    return ok;
}

void TerminalTabPane::setCustomTitle(const QString &name) {
    const QString cleaned = name.trimmed();
    if (m_customTitle == cleaned) {
        return;
    }
    m_customTitle = cleaned;
    Q_EMIT titleChanged(title());
}

QList<TerminalWidget *> TerminalTabPane::terminals() const {
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    return all;
}

int TerminalTabPane::terminalCount() const {
    return static_cast<int>(terminals().size());
}

QString TerminalTabPane::currentWorkingDirectory() const {
    return m_active ? m_active->currentWorkingDirectory() : QString();
}

QString TerminalTabPane::liveWorkingDirectory() const {
    return m_active ? m_active->liveWorkingDirectory() : QString();
}

void TerminalTabPane::focusActive() {
    if (m_active) {
        activateTerminal(m_active);
    }
}

void TerminalTabPane::splitActive(
    Qt::Orientation orientation,
    const std::optional<GhosttyUnionShell::ShellProfile> &profileOverride) {
    if (!m_active) {
        return;
    }
    if (m_zoomed) {
        toggleZoom();
    }
    clearPreZoomRatios();

    auto *parentSplitter = qobject_cast<QSplitter *>(m_active->parentWidget());
    if (!parentSplitter) {
        return;
    }

    const int idx = parentSplitter->indexOf(m_active);
    const GhosttyUnionShell::ShellProfile activeProfile = m_active->shellProfile();
    const GhosttyUnionShell::ShellProfile targetProfile =
        (profileOverride.has_value() && profileOverride->isValid()) ? *profileOverride : activeProfile;
    const QString liveCwd = m_active->liveWorkingDirectory();
    const QString cwd = profileOverride.has_value()
                            ? GhosttyUnionShell::resolveInitialCwd(
                                  targetProfile, QString(), liveCwd, activeProfile.kind)
                            : GhosttyUnionShell::resolveInitialCwd(
                                  targetProfile, liveCwd, liveCwd, activeProfile.kind);
    TerminalWidget *child = createTerminal(cwd, {}, targetProfile);

    m_suppressFocusTracking = true;
    if (parentSplitter->orientation() == orientation || parentSplitter->count() == 1) {
        parentSplitter->setOrientation(orientation);
        parentSplitter->insertWidget(idx + 1, child);
        const int n = parentSplitter->count();
        QList<int> sizes;
        sizes.reserve(n);
        const int eq = std::max(100, (orientation == Qt::Horizontal ? parentSplitter->width() : parentSplitter->height()) / n);
        for (int i = 0; i < n; ++i) {
            sizes.append(eq);
        }
        parentSplitter->setSizes(sizes);
    } else {
        const QList<int> origSizes = parentSplitter->sizes();
        auto *nested = new QSplitter(orientation);
        nested->resize(m_active->size());
        nested->setHandleWidth(2);
        nested->setChildrenCollapsible(false);
        nested->setFocusPolicy(Qt::NoFocus);
        nested->setStyleSheet(m_rootSplitter->styleSheet());

        TerminalWidget *existing = m_active;
        parentSplitter->replaceWidget(idx, nested);
        nested->addWidget(existing);
        nested->addWidget(child);
        existing->show();
        child->show();
        nested->show();
        parentSplitter->setSizes(origSizes);

        const int half = std::max(100, (orientation == Qt::Horizontal ? nested->width() : nested->height()) / 2);
        nested->setSizes({half, half});
    }
    m_suppressFocusTracking = false;

    activateTerminal(child);
    syncBroadcastState();
    Q_EMIT paneLayoutChanged();
}

bool TerminalTabPane::splitTerminal(
    TerminalWidget *term,
    Qt::Orientation orientation,
    const std::optional<GhosttyUnionShell::ShellProfile> &profileOverride) {
    if (!term) {
        return false;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (!all.contains(term)) {
        return false;
    }
    activateTerminal(term);
    splitActive(orientation, profileOverride);
    return true;
}

bool TerminalTabPane::closeActive() {
    if (!m_active) {
        return false;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() <= 1) {
        return false;
    }
    if (m_active->isMobileLeased()) {
        Q_EMIT leasedCloseRequested(this, m_active);
        return true;
    }
    removeTerminalWidget(m_active, true);
    return true;
}

bool TerminalTabPane::closeTerminal(TerminalWidget *term) {
    if (!term) {
        return false;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() <= 1 || !all.contains(term)) {
        return false;
    }
    removeTerminalWidget(term, true);
    return true;
}

TerminalWidget *TerminalTabPane::chooseNextFocusAfterRemoving(const TerminalWidget *removing,
                                                              const QSplitter *parentSplitter,
                                                              int removedIdx) const {
    if (m_active && m_active != removing) {
        return m_active;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    for (const QPointer<TerminalWidget> &candidate : m_focusHistory) {
        if (candidate && candidate.data() != removing && all.contains(candidate.data())) {
            return candidate.data();
        }
    }
    if (parentSplitter && removedIdx >= 0) {
        if (removedIdx > 0) {
            if (TerminalWidget *prev = lastTerminalIn(parentSplitter->widget(removedIdx - 1))) {
                if (prev != removing) {
                    return prev;
                }
            }
        }
        if (removedIdx + 1 < parentSplitter->count()) {
            if (TerminalWidget *next = firstTerminalIn(parentSplitter->widget(removedIdx + 1))) {
                if (next != removing) {
                    return next;
                }
            }
        }
    }
    for (TerminalWidget *candidate : all) {
        if (candidate != removing) {
            return candidate;
        }
    }
    return nullptr;
}

void TerminalTabPane::removeTerminalWidget(TerminalWidget *term, bool deleteIt) {
    if (!term) {
        return;
    }
    clearDropOverlay();
    term->setBroadcastActive(false);
    const auto removed = std::ranges::remove_if(
        m_focusHistory,
        [term](const QPointer<TerminalWidget> &p) { return p.isNull() || p.data() == term; });
    m_focusHistory.erase(removed.begin(), removed.end());

    if (m_zoomed) {
        m_zoomed = false;
        setSplitTreeVisibility(m_rootSplitter, true);
    }
    clearPreZoomRatios();

    QList<TerminalWidget *> allBefore;
    collectTerminals(m_rootSplitter, allBefore);
    if (allBefore.size() <= 1) {
        m_suppressFocusTracking = true;
        term->clearFocus();
        term->hide();
        term->setParent(nullptr);
        if (deleteIt) {
            term->deleteLater();
        }
        m_suppressFocusTracking = false;
        m_active = nullptr;
        Q_EMIT emptied(this);
        return;
    }

    auto *parentSplitter = qobject_cast<QSplitter *>(term->parentWidget());
    const int removedIdx = parentSplitter ? parentSplitter->indexOf(term) : -1;
    TerminalWidget *nextActive = chooseNextFocusAfterRemoving(term, parentSplitter, removedIdx);

    m_suppressFocusTracking = true;
    term->clearFocus();
    term->hide();
    term->setParent(nullptr);
    if (deleteIt) {
        term->deleteLater();
    }
    if (parentSplitter) {
        collapseSingleChildSplitter(parentSplitter);
    }
    m_suppressFocusTracking = false;

    QList<TerminalWidget *> remaining;
    collectTerminals(m_rootSplitter, remaining);
    if (remaining.isEmpty()) {
        m_active = nullptr;
        Q_EMIT emptied(this);
        return;
    }
    if (!nextActive || !remaining.contains(nextActive)) {
        nextActive = remaining.first();
    }
    activateTerminal(nextActive);
    Q_EMIT paneLayoutChanged();
}

void TerminalTabPane::collapseSingleChildSplitter(QSplitter *splitter) const {
    while (splitter && splitter != m_rootSplitter && splitter->count() == 1) {
        QWidget *onlyChild = splitter->widget(0);
        auto *grand = qobject_cast<QSplitter *>(splitter->parentWidget());
        if (!grand || !onlyChild) {
            break;
        }
        const int idx = grand->indexOf(splitter);
        const QList<int> sizes = grand->sizes();
        grand->replaceWidget(idx, onlyChild);
        onlyChild->show();
        grand->setSizes(sizes);
        splitter->deleteLater();
        splitter = grand;
    }

    while (m_rootSplitter && m_rootSplitter->count() == 1) {
        auto *sub = qobject_cast<QSplitter *>(m_rootSplitter->widget(0));
        if (!sub) {
            break;
        }
        const Qt::Orientation subOrient = sub->orientation();
        const QList<int> subSizes = sub->sizes();
        QList<QWidget *> children;
        children.reserve(sub->count());
        for (int i = 0; i < sub->count(); ++i) {
            children.append(sub->widget(i));
        }
        sub->hide();
        sub->setParent(nullptr);
        m_rootSplitter->setOrientation(subOrient);
        for (QWidget *child : children) {
            m_rootSplitter->addWidget(child);
            child->show();
        }
        m_rootSplitter->setSizes(subSizes);
        sub->deleteLater();
    }
}

void TerminalTabPane::collectTerminals(const QSplitter *root, QList<TerminalWidget *> &out) {
    if (!root) {
        return;
    }
    for (int i = 0; i < root->count(); ++i) {
        QWidget *w = root->widget(i);
        if (auto *term = qobject_cast<TerminalWidget *>(w)) {
            out.append(term);
        } else if (auto *sub = qobject_cast<QSplitter *>(w)) {
            collectTerminals(sub, out);
        }
    }
}

TerminalWidget *TerminalTabPane::findDirectionalNeighbor(const TerminalWidget *origin, int dx, int dy) const {
    if (!origin || m_zoomed) {
        return nullptr;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() <= 1) {
        return nullptr;
    }

    const QPoint curCenter = origin->mapTo(this, origin->rect().center());
    TerminalWidget *best = nullptr;
    double bestScore = std::numeric_limits<double>::max();

    for (TerminalWidget *candidate : all) {
        if (candidate == origin || !candidate->isVisible()) {
            continue;
        }
        const QPoint c = candidate->mapTo(this, candidate->rect().center());
        const int vx = c.x() - curCenter.x();
        const int vy = c.y() - curCenter.y();
        const int primary = vx * dx + vy * dy;
        if (primary <= 0) {
            continue;
        }
        const int cross = std::abs(vx * dy) + std::abs(vy * dx);
        const double score = static_cast<double>(primary) + static_cast<double>(cross) * 2.5;
        if (score < bestScore) {
            bestScore = score;
            best = candidate;
        }
    }
    return best;
}

void TerminalTabPane::navigateSplit(int dx, int dy) {
    if (TerminalWidget *best = findDirectionalNeighbor(m_active, dx, dy)) {
        activateTerminal(best);
    }
}

void TerminalTabPane::resizeSplit(int dx, int dy, int stepPx) const {
    if (!m_active || m_zoomed) {
        return;
    }
    const Qt::Orientation targetOrient = (dx != 0) ? Qt::Horizontal : Qt::Vertical;
    const int delta = (dx != 0 ? dx : dy) * stepPx;

    QWidget *cur = m_active;
    while (cur && cur != this) {
        auto *splitter = qobject_cast<QSplitter *>(cur->parentWidget());
        if (splitter && splitter->orientation() == targetOrient && splitter->count() > 1) {
            const int idx = splitter->indexOf(cur);
            QList<int> sizes = splitter->sizes();
            const int neighbor = (idx + 1 < sizes.size()) ? idx + 1 : idx - 1;
            if (neighbor >= 0 && neighbor < sizes.size()) {
                const int newSelf = std::max(80, sizes[idx] + delta);
                const int diff = newSelf - sizes[idx];
                const int newOther = std::max(80, sizes[neighbor] - diff);
                sizes[idx] = newSelf;
                sizes[neighbor] = newOther;
                splitter->setSizes(sizes);
            }
            return;
        }
        cur = splitter;
    }
}

bool TerminalTabPane::swapTerminals(TerminalWidget *a, TerminalWidget *b) {
    if (!a || !b || a == b) {
        return false;
    }
    if (m_zoomed) {
        toggleZoom();
    }
    clearPreZoomRatios();
    auto *parentA = qobject_cast<QSplitter *>(a->parentWidget());
    auto *parentB = qobject_cast<QSplitter *>(b->parentWidget());
    if (!parentA || !parentB) {
        return false;
    }
    const int idxA = parentA->indexOf(a);
    const int idxB = parentB->indexOf(b);
    if (idxA < 0 || idxB < 0) {
        return false;
    }

    const QList<int> sizesA = parentA->sizes();
    const QList<int> sizesB = parentB->sizes();

    m_suppressFocusTracking = true;
    auto *placeholder = new QWidget();
    parentA->replaceWidget(idxA, placeholder);
    parentB->replaceWidget(idxB, a);
    parentA->replaceWidget(idxA, b);
    delete placeholder;

    if (parentA == parentB) {
        parentA->setSizes(sizesA);
    } else {
        parentA->setSizes(sizesA);
        parentB->setSizes(sizesB);
    }
    a->show();
    b->show();
    m_suppressFocusTracking = false;

    activateTerminal(a);
    return true;
}

bool TerminalTabPane::dockTerminal(TerminalWidget *source, TerminalWidget *target, DropZone zone) {
    if (!source || zone == DropZone::None) {
        return false;
    }
    if (zone == DropZone::CenterSwap) {
        return swapTerminals(source, target);
    }
    if (zone == DropZone::DetachTab) {
        return detachTerminalToNewTab(source);
    }

    const bool isRootZone = (zone == DropZone::RootLeft || zone == DropZone::RootRight ||
                             zone == DropZone::RootTop || zone == DropZone::RootBottom);
    if (!isRootZone && (!target || target == source)) {
        return false;
    }

    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (!all.contains(source) || all.size() < 2) {
        return false;
    }

    if (m_zoomed) {
        toggleZoom();
    }
    clearPreZoomRatios();

    m_suppressFocusTracking = true;
    auto *oldParent = qobject_cast<QSplitter *>(source->parentWidget());
    source->clearFocus();
    source->hide();
    source->setParent(nullptr);
    if (oldParent) {
        collapseSingleChildSplitter(oldParent);
    }

    if (isRootZone) {
        const Qt::Orientation orient = (zone == DropZone::RootLeft || zone == DropZone::RootRight)
                                           ? Qt::Horizontal
                                           : Qt::Vertical;
        const bool insertFirst = (zone == DropZone::RootLeft || zone == DropZone::RootTop);

        if (m_rootSplitter->orientation() == orient || m_rootSplitter->count() <= 1) {
            QList<int> origSizes = m_rootSplitter->sizes();
            const int total = (orient == Qt::Horizontal) ? std::max(200, m_rootSplitter->width())
                                                         : std::max(200, m_rootSplitter->height());
            const int slice = std::max(100, total / (m_rootSplitter->count() + 1));
            for (int &sz : origSizes) {
                sz = std::max(80, sz - slice / std::max(1, static_cast<int>(origSizes.size())));
            }
            m_rootSplitter->setOrientation(orient);
            if (insertFirst) {
                m_rootSplitter->insertWidget(0, source);
                origSizes.prepend(slice);
            } else {
                m_rootSplitter->addWidget(source);
                origSizes.append(slice);
            }
            m_rootSplitter->setSizes(origSizes);
        } else {
            const Qt::Orientation oldOrient = m_rootSplitter->orientation();
            const QList<int> origSizes = m_rootSplitter->sizes();
            QList<QWidget *> existing;
            existing.reserve(m_rootSplitter->count());
            for (int i = 0; i < m_rootSplitter->count(); ++i) {
                existing.append(m_rootSplitter->widget(i));
            }
            auto *inner = new QSplitter(oldOrient);
            inner->resize(m_rootSplitter->size());
            inner->setHandleWidth(2);
            inner->setChildrenCollapsible(false);
            inner->setFocusPolicy(Qt::NoFocus);
            inner->setStyleSheet(m_rootSplitter->styleSheet());
            for (QWidget *w : existing) {
                inner->addWidget(w);
            }

            m_rootSplitter->setOrientation(orient);
            if (insertFirst) {
                m_rootSplitter->addWidget(source);
                m_rootSplitter->addWidget(inner);
            } else {
                m_rootSplitter->addWidget(inner);
                m_rootSplitter->addWidget(source);
            }
            for (QWidget *w : existing) {
                w->show();
            }
            inner->show();
            inner->setSizes(origSizes);
            const int half = std::max(100, ((orient == Qt::Horizontal) ? m_rootSplitter->width() : m_rootSplitter->height()) / 2);
            m_rootSplitter->setSizes({half, half});
        }
    } else {
        auto *targetSplitter = qobject_cast<QSplitter *>(target->parentWidget());
        const int tIdx = targetSplitter ? targetSplitter->indexOf(target) : -1;
        if (!targetSplitter || tIdx < 0) {
            m_rootSplitter->addWidget(source);
            source->show();
            m_suppressFocusTracking = false;
            activateTerminal(source);
            return false;
        }

        const Qt::Orientation orient = (zone == DropZone::Left || zone == DropZone::Right)
                                           ? Qt::Horizontal
                                           : Qt::Vertical;
        const bool insertBefore = (zone == DropZone::Left || zone == DropZone::Top);

        if (targetSplitter->orientation() == orient || targetSplitter->count() == 1) {
            QList<int> sizes = targetSplitter->sizes();
            const int slotSize = (tIdx < sizes.size() && sizes[tIdx] > 0) ? sizes[tIdx] : 200;
            const int halfA = std::max(80, slotSize / 2);
            const int halfB = std::max(80, slotSize - halfA);
            targetSplitter->setOrientation(orient);
            if (tIdx < sizes.size()) {
                sizes[tIdx] = insertBefore ? halfB : halfA;
                sizes.insert(insertBefore ? tIdx : tIdx + 1, insertBefore ? halfA : halfB);
            }
            targetSplitter->insertWidget(insertBefore ? tIdx : tIdx + 1, source);
            if (sizes.size() == targetSplitter->count()) {
                targetSplitter->setSizes(sizes);
            }
        } else {
            const QList<int> origSizes = targetSplitter->sizes();
            auto *nested = new QSplitter(orient);
            nested->resize(target->size());
            nested->setHandleWidth(2);
            nested->setChildrenCollapsible(false);
            nested->setFocusPolicy(Qt::NoFocus);
            nested->setStyleSheet(m_rootSplitter->styleSheet());

            targetSplitter->replaceWidget(tIdx, nested);
            if (insertBefore) {
                nested->addWidget(source);
                nested->addWidget(target);
            } else {
                nested->addWidget(target);
                nested->addWidget(source);
            }
            target->show();
            nested->show();
            targetSplitter->setSizes(origSizes);

            const int half = std::max(100, ((orient == Qt::Horizontal) ? nested->width() : nested->height()) / 2);
            nested->setSizes({half, half});
        }
    }

    source->show();
    m_suppressFocusTracking = false;
    activateTerminal(source);
    return true;
}

bool TerminalTabPane::moveSplit(int dx, int dy) {
    if (!m_active || m_zoomed) {
        return false;
    }
    if (TerminalWidget *neighbor = findDirectionalNeighbor(m_active, dx, dy)) {
        return swapTerminals(m_active, neighbor);
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() < 2) {
        return false;
    }
    const DropZone rootZone = (dx < 0) ? DropZone::RootLeft
                                       : (dx > 0 ? DropZone::RootRight
                                                 : (dy < 0 ? DropZone::RootTop : DropZone::RootBottom));
    return dockTerminal(m_active, nullptr, rootZone);
}

void TerminalTabPane::rotateSplitOrientation() {
    if (!m_active || m_zoomed) {
        return;
    }
    clearPreZoomRatios();
    auto *splitter = qobject_cast<QSplitter *>(m_active->parentWidget());
    if (!splitter || splitter->count() <= 1) {
        return;
    }
    const QList<int> origSizes = splitter->sizes();
    splitter->setOrientation(splitter->orientation() == Qt::Horizontal ? Qt::Vertical : Qt::Horizontal);
    splitter->setSizes(origSizes);
    activateTerminal(m_active);
}

void TerminalTabPane::equalizeSplits() {
    if (m_zoomed) {
        return;
    }
    clearPreZoomRatios();
    equalizeSplitterRecursive(m_rootSplitter);
    if (m_active) {
        activateTerminal(m_active);
    }
}

bool TerminalTabPane::detachTerminalToNewTab(TerminalWidget *term) {
    if (!term) {
        return false;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() < 2 || !all.contains(term)) {
        return false;
    }
    static_cast<void>(term->disconnect(this));
    removeTerminalWidget(term, /*deleteIt=*/false);
    Q_EMIT detachToNewTabRequested(term);
    return true;
}

void TerminalTabPane::setSplitTreeVisibility(QWidget *node, bool unzoomed) {
    if (auto *term = qobject_cast<TerminalWidget *>(node)) {
        term->setVisible(unzoomed || term == m_active);
    } else if (auto *splitter = qobject_cast<QSplitter *>(node)) {
        bool hasVisible = false;
        for (int i = 0; i < splitter->count(); ++i) {
            QWidget *child = splitter->widget(i);
            setSplitTreeVisibility(child, unzoomed);
            if (!child->isHidden()) {
                hasVisible = true;
            }
        }
        splitter->setVisible(unzoomed || hasVisible);
    }
}

void TerminalTabPane::toggleZoom() {
    if (!m_active) {
        return;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() <= 1 && !m_zoomed) {
        return;
    }
    if (!m_zoomed) {
        snapshotPreZoomRatios();
    } else {
        clearPreZoomRatios();
    }
    m_zoomed = !m_zoomed;
    setSplitTreeVisibility(m_rootSplitter, !m_zoomed);
    activateTerminal(m_active);
}

void TerminalTabPane::updateSplitDimming() const {
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    const bool multiSplitVisible = !m_zoomed && all.size() > 1;
    for (TerminalWidget *w : all) {
        w->setUnfocusedSplitDimmed(multiSplitVisible && w != m_active);
        w->setActiveSplitAccent(multiSplitVisible && w == m_active);
        w->setSplitRearrangeable(multiSplitVisible);
    }
}

bool TerminalTabPane::computeDropTarget(TerminalWidget *source,
                                        const QPoint &globalPos,
                                        TerminalWidget *&targetOut,
                                        DropZone &zoneOut,
                                        QRect &previewRectOut,
                                        QString &labelOut) const {
    targetOut = nullptr;
    zoneOut = DropZone::None;
    previewRectOut = QRect();
    labelOut.clear();

    if (!source || m_zoomed) {
        return false;
    }
    QList<TerminalWidget *> all;
    collectTerminals(m_rootSplitter, all);
    if (all.size() < 2 || !all.contains(source)) {
        return false;
    }

    const QPoint localPos = mapFromGlobal(globalPos);
    if (localPos.y() < 0 && localPos.y() >= -48 && localPos.x() >= 0 && localPos.x() <= width()) {
        zoneOut = DropZone::DetachTab;
        previewRectOut = QRect(4, 2, std::max(40, width() - 8), 28);
        labelOut = QStringLiteral("Move Split to New Tab");
        return true;
    }

    if (!rect().contains(localPos)) {
        return false;
    }

    const int dLeft = localPos.x();
    const int dRight = width() - 1 - localPos.x();
    const int dTop = localPos.y();
    const int dBottom = height() - 1 - localPos.y();
    const int minEdgeDist = std::min({dLeft, dRight, dTop, dBottom});
    if (minEdgeDist < 18) {
        DropZone candidateZone = DropZone::RootLeft;
        Qt::Orientation candidateOrient = Qt::Horizontal;
        QRect candidateRect;
        QString candidateLabel;
        if (minEdgeDist == dLeft) {
            candidateZone = DropZone::RootLeft;
            candidateOrient = Qt::Horizontal;
            const int w = std::max(80, width() / 3);
            candidateRect = QRect(0, 0, w, height());
            candidateLabel = QStringLiteral("Dock Full Left");
        } else if (minEdgeDist == dRight) {
            candidateZone = DropZone::RootRight;
            candidateOrient = Qt::Horizontal;
            const int w = std::max(80, width() / 3);
            candidateRect = QRect(width() - w, 0, w, height());
            candidateLabel = QStringLiteral("Dock Full Right");
        } else if (minEdgeDist == dTop) {
            candidateZone = DropZone::RootTop;
            candidateOrient = Qt::Vertical;
            const int h = std::max(60, height() / 3);
            candidateRect = QRect(0, 0, width(), h);
            candidateLabel = QStringLiteral("Dock Full Top");
        } else {
            candidateZone = DropZone::RootBottom;
            candidateOrient = Qt::Vertical;
            const int h = std::max(60, height() / 3);
            candidateRect = QRect(0, height() - h, width(), h);
            candidateLabel = QStringLiteral("Dock Full Bottom");
        }
        if (all.size() > 2 || m_rootSplitter->orientation() != candidateOrient) {
            zoneOut = candidateZone;
            previewRectOut = candidateRect;
            labelOut = candidateLabel;
            return true;
        }
    }

    TerminalWidget *candidate = nullptr;
    QRect candidateRect;
    for (TerminalWidget *w : all) {
        if (!w->isVisible()) {
            continue;
        }
        const QRect wr(w->mapTo(this, QPoint(0, 0)), w->size());
        if (wr.contains(localPos)) {
            candidate = w;
            candidateRect = wr;
            break;
        }
    }
    if (!candidate || candidate == source) {
        return false;
    }

    const qreal nx = static_cast<qreal>(localPos.x() - candidateRect.left()) / std::max(1, candidateRect.width());
    const qreal ny = static_cast<qreal>(localPos.y() - candidateRect.top()) / std::max(1, candidateRect.height());
    const qreal eL = nx;
    const qreal eR = 1.0 - nx;
    const qreal eT = ny;
    const qreal eB = 1.0 - ny;
    const qreal minNorm = std::min({eL, eR, eT, eB});

    targetOut = candidate;
    if (minNorm >= 0.25) {
        zoneOut = DropZone::CenterSwap;
        previewRectOut = candidateRect.adjusted(4, 4, -4, -4);
        labelOut = QStringLiteral("Swap Panes");
        return true;
    }
    if (minNorm == eL) {
        zoneOut = DropZone::Left;
        previewRectOut = QRect(candidateRect.left(), candidateRect.top(), candidateRect.width() / 2, candidateRect.height());
        labelOut = QStringLiteral("Dock Left");
    } else if (minNorm == eR) {
        zoneOut = DropZone::Right;
        const int halfW = candidateRect.width() / 2;
        previewRectOut = QRect(candidateRect.left() + candidateRect.width() - halfW, candidateRect.top(), halfW, candidateRect.height());
        labelOut = QStringLiteral("Dock Right");
    } else if (minNorm == eT) {
        zoneOut = DropZone::Top;
        previewRectOut = QRect(candidateRect.left(), candidateRect.top(), candidateRect.width(), candidateRect.height() / 2);
        labelOut = QStringLiteral("Dock Top");
    } else {
        zoneOut = DropZone::Bottom;
        const int halfH = candidateRect.height() / 2;
        previewRectOut = QRect(candidateRect.left(), candidateRect.top() + candidateRect.height() - halfH, candidateRect.width(), halfH);
        labelOut = QStringLiteral("Dock Bottom");
    }
    return true;
}

TerminalTabPane::DropZone TerminalTabPane::previewDropZoneForTesting(TerminalWidget *source,
                                                                     const QPoint &globalPos) const {
    TerminalWidget *target = nullptr;
    DropZone zone = DropZone::None;
    QRect previewRect;
    QString label;
    computeDropTarget(source, globalPos, target, zone, previewRect, label);
    return zone;
}

void TerminalTabPane::onSplitDragMoved(TerminalWidget *source, const QPoint &globalPos) const {
    TerminalWidget *target = nullptr;
    DropZone zone = DropZone::None;
    QRect previewRect;
    QString label;
    if (computeDropTarget(source, globalPos, target, zone, previewRect, label) && m_dropOverlay) {
        m_dropOverlay->setPreview(previewRect, label);
    } else {
        clearDropOverlay();
    }
}

void TerminalTabPane::onSplitDragReleased(TerminalWidget *source, const QPoint &globalPos) {
    TerminalWidget *target = nullptr;
    DropZone zone = DropZone::None;
    QRect previewRect;
    QString label;
    const bool valid = computeDropTarget(source, globalPos, target, zone, previewRect, label);
    clearDropOverlay();
    if (!valid) {
        return;
    }
    if (zone == DropZone::DetachTab) {
        detachTerminalToNewTab(source);
    } else if (zone == DropZone::CenterSwap) {
        swapTerminals(source, target);
    } else {
        dockTerminal(source, target, zone);
    }
}

void TerminalTabPane::clearDropOverlay() const {
    if (m_dropOverlay) {
        m_dropOverlay->clearPreview();
    }
}
