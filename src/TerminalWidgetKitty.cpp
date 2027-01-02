#include "TerminalWidget.h"
#include "TerminalImageLightbox.h"
#include "ThemePalette.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QImageReader>
#include <QPainter>
#include <QRegularExpression>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

bool decodeKittyImagePayload(void * /*userdata*/,
                             const GhosttyAllocator *allocator,
                             const uint8_t *data,
                             size_t dataLen,
                             GhosttySysImage *out) {
    if (!data || dataLen == 0 || dataLen > 128ULL * 1024ULL * 1024ULL || !out) {
        return false;
    }

    const QByteArray raw = QByteArray::fromRawData(reinterpret_cast<const char *>(data),
                                                   static_cast<qsizetype>(dataLen));
    QBuffer buffer;
    buffer.setData(raw);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return false;
    }

    QImageReader reader(&buffer);
    reader.setAllocationLimit(256);
    QImage decoded = reader.read();
    if (decoded.isNull() || decoded.width() <= 0 || decoded.height() <= 0) {
        return false;
    }
    if (decoded.format() != QImage::Format_RGBA8888) {
        decoded = decoded.convertToFormat(QImage::Format_RGBA8888);
    }
    if (decoded.isNull()) {
        return false;
    }

    const auto w = static_cast<uint64_t>(decoded.width());
    const auto h = static_cast<uint64_t>(decoded.height());
    if (w == 0 || h == 0 || w > 16384ULL || h > 16384ULL || w * h > 64ULL * 1024ULL * 1024ULL) {
        return false;
    }

    const size_t rowBytes = static_cast<size_t>(w * 4ULL);
    const size_t totalBytes = static_cast<size_t>(w * h * 4ULL);
    uint8_t *dst = ghostty_alloc(allocator, totalBytes);
    if (!dst) {
        return false;
    }

    if (static_cast<size_t>(decoded.bytesPerLine()) == rowBytes) {
        std::memcpy(dst, decoded.constBits(), totalBytes);
    } else {
        for (int y = 0; y < decoded.height(); ++y) {
            std::memcpy(dst + static_cast<size_t>(y) * rowBytes, decoded.constScanLine(y), rowBytes);
        }
    }

    out->width = static_cast<uint32_t>(w);
    out->height = static_cast<uint32_t>(h);
    out->data = dst;
    out->data_len = totalBytes;
    return true;
}

void installGhosttySysImageDecoder() {
    static std::once_flag once;
    std::call_once(once, []() {
        ghostty_sys_set(GHOSTTY_SYS_OPT_DECODE_PNG,
                        reinterpret_cast<const void *>(&decodeKittyImagePayload));
    });
}

} // namespace

void TerminalWidget::ensureKittyImageDecoderInstalled() {
    installGhosttySysImageDecoder();
}

void TerminalWidget::appendOscCaptureBytes(const uint8_t *bytes, size_t count) {
    if (!bytes || count == 0 || m_oscCaptureState == OscCaptureState::Idle) {
        return;
    }
    static constexpr char kOsc1337Prefix[] = "1337;file=";
    static constexpr qsizetype kPrefixLen = sizeof(kOsc1337Prefix) - 1;
    static constexpr size_t kMaxOsc1337Bytes = 32ULL * 1024ULL * 1024ULL;

    size_t idx = 0;
    if (m_oscCaptureState == OscCaptureState::CheckingPrefix) {
        while (idx < count && m_osc1337Buffer.size() < kPrefixLen) {
            const char ch = static_cast<char>(bytes[idx]);
            const char lower = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
            if (lower != kOsc1337Prefix[m_osc1337Buffer.size()]) {
                m_oscCaptureState = OscCaptureState::Idle;
                m_osc1337Buffer.clear();
                return;
            }
            m_osc1337Buffer.append(ch);
            ++idx;
        }
        if (m_osc1337Buffer.size() == kPrefixLen) {
            m_oscCaptureState = OscCaptureState::Capturing1337File;
        }
    }

    if (m_oscCaptureState == OscCaptureState::Capturing1337File && idx < count) {
        const size_t rem = count - idx;
        if (static_cast<size_t>(m_osc1337Buffer.size()) + rem > kMaxOsc1337Bytes) {
            m_oscCaptureState = OscCaptureState::Idle;
            m_osc1337Buffer.clear();
            return;
        }
        m_osc1337Buffer.append(reinterpret_cast<const char *>(bytes + idx),
                               static_cast<qsizetype>(rem));
    }
}

void TerminalWidget::onKittyAnimationTimer() {
    if (!m_terminal || m_renderHeld) {
        return;
    }
    updateRenderState(false);
    update();
}

const TerminalWidget::CachedKittyTexture *TerminalWidget::ensureKittyTexture(
    GhosttyKittyGraphics kg,
    uint32_t imageId,
    uint64_t expectedGeneration) {
    if (!kg || imageId == 0) {
        return nullptr;
    }

    if (expectedGeneration != 0) {
        auto it = m_textureCache.constFind(expectedGeneration);
        if (it != m_textureCache.constEnd() && it->imageId == imageId && !it->premulImage.isNull()) {
            return &it.value();
        }
    }

    const GhosttyKittyGraphicsImage imgHandle = ghostty_kitty_graphics_image(kg, imageId);
    if (!imgHandle) {
        return nullptr;
    }

    uint64_t actualGen = 0;
    uint32_t imgW = 0;
    uint32_t imgH = 0;
    GhosttyKittyImageFormat fmt = GHOSTTY_KITTY_IMAGE_FORMAT_RGBA;
    GhosttyString pixels{};

    if (ghostty_kitty_graphics_image_get(imgHandle, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_GENERATION, &actualGen) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(imgHandle, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_WIDTH, &imgW) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(imgHandle, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_HEIGHT, &imgH) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(imgHandle, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_FORMAT, &fmt) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(imgHandle, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_PIXELS, &pixels) != GHOSTTY_SUCCESS) {
        return nullptr;
    }

    if (actualGen == 0 || imgW == 0 || imgH == 0 || imgW > 16384U || imgH > 16384U || !pixels.ptr || pixels.len == 0) {
        return nullptr;
    }

    auto existing = m_textureCache.constFind(actualGen);
    if (existing != m_textureCache.constEnd() && existing->imageId == imageId && !existing->premulImage.isNull()) {
        return &existing.value();
    }

    QImage premul;
    const auto w = static_cast<int>(imgW);
    const auto h = static_cast<int>(imgH);
    const size_t pixelCount = static_cast<size_t>(imgW) * static_cast<size_t>(imgH);

    switch (fmt) {
    case GHOSTTY_KITTY_IMAGE_FORMAT_RGBA: {
        if (pixels.len < pixelCount * 4ULL) {
            return nullptr;
        }
        const QImage view(pixels.ptr, w, h, w * 4, QImage::Format_RGBA8888);
        premul = view.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        break;
    }
    case GHOSTTY_KITTY_IMAGE_FORMAT_RGB: {
        if (pixels.len < pixelCount * 3ULL) {
            return nullptr;
        }
        const QImage view(pixels.ptr, w, h, w * 3, QImage::Format_RGB888);
        premul = view.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        break;
    }
    case GHOSTTY_KITTY_IMAGE_FORMAT_GRAY: {
        if (pixels.len < pixelCount) {
            return nullptr;
        }
        const QImage view(pixels.ptr, w, h, w, QImage::Format_Grayscale8);
        premul = view.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        break;
    }
    case GHOSTTY_KITTY_IMAGE_FORMAT_GRAY_ALPHA: {
        if (pixels.len < pixelCount * 2ULL) {
            return nullptr;
        }
        QImage rgba(w, h, QImage::Format_RGBA8888);
        for (int y = 0; y < h; ++y) {
            uint8_t *dstRow = rgba.scanLine(y);
            const uint8_t *srcRow = pixels.ptr + static_cast<size_t>(y) * static_cast<size_t>(w) * 2ULL;
            for (int x = 0; x < w; ++x) {
                const uint8_t lum = srcRow[x * 2];
                const uint8_t alpha = srcRow[x * 2 + 1];
                dstRow[x * 4 + 0] = lum;
                dstRow[x * 4 + 1] = lum;
                dstRow[x * 4 + 2] = lum;
                dstRow[x * 4 + 3] = alpha;
            }
        }
        premul = rgba.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        break;
    }
    default:
        return nullptr;
    }

    if (premul.isNull()) {
        return nullptr;
    }

    CachedKittyTexture entry;
    entry.imageId = imageId;
    entry.imageGeneration = actualGen;
    entry.pixelWidth = w;
    entry.pixelHeight = h;
    entry.premulImage = std::move(premul);
    auto inserted = m_textureCache.insert(actualGen, std::move(entry));
    return &inserted.value();
}

void TerminalWidget::pruneKittyTextureCache(GhosttyKittyGraphics kg) {
    if (m_textureCache.isEmpty()) {
        return;
    }
    if (!kg) {
        m_textureCache.clear();
        return;
    }
    for (auto it = m_textureCache.begin(); it != m_textureCache.end();) {
        const GhosttyKittyGraphicsImage img = ghostty_kitty_graphics_image(kg, it->imageId);
        uint64_t liveGen = 0;
        if (!img ||
            ghostty_kitty_graphics_image_get(img, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_GENERATION, &liveGen) != GHOSTTY_SUCCESS ||
            liveGen != it->imageGeneration) {
            it = m_textureCache.erase(it);
        } else {
            ++it;
        }
    }
}

void TerminalWidget::refreshImagePlacements(bool forceRebuild) {
    if (!m_terminal || !m_renderState || !m_imageIter) {
        return;
    }

    GhosttyKittyGraphics kg = nullptr;
    uint64_t storageGen = 0;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &kg) == GHOSTTY_SUCCESS && kg) {
        ghostty_kitty_graphics_get(kg, GHOSTTY_KITTY_GRAPHICS_DATA_GENERATION, &storageGen);
    }

    uint64_t placementsGen = 0;
    ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_IMAGE_PLACEMENTS_GENERATION, &placementsGen);

    const bool storageChanged = (storageGen != m_lastKittyStorageGen);
    if (storageChanged) {
        pruneKittyTextureCache(kg);
        m_lastKittyStorageGen = storageGen;
    }

    if (placementsGen == 0 && storageGen == 0) {
        m_visiblePlacements.clear();
        m_lastPlacementsGen = 0;
        m_placementsInitialized = true;
        return;
    }

    if (!forceRebuild && m_placementsInitialized && !storageChanged && placementsGen == m_lastPlacementsGen) {
        // Refresh any active textures whose per-image generation updated (e.g. animation frames)
        if (kg) {
            for (const VisibleImagePlacement &pl : m_visiblePlacements) {
                ensureKittyTexture(kg, pl.imageId, pl.imageGeneration);
            }
        }
        return;
    }

    m_lastPlacementsGen = placementsGen;
    m_placementsInitialized = true;
    m_visiblePlacements.clear();

    if (ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_IMAGE_ITERATOR, &m_imageIter) != GHOSTTY_SUCCESS) {
        return;
    }

    const qreal scaleX = static_cast<qreal>(m_cellWidth) / static_cast<qreal>(std::max(1, m_appliedVtCellWidth));
    const qreal scaleY = static_cast<qreal>(m_cellHeight) / static_cast<qreal>(std::max(1, m_appliedVtCellHeight));

    size_t orderIdx = 0;
    while (ghostty_render_state_image_iterator_next(m_imageIter)) {
        VisibleImagePlacement pl;
        pl.orderIndex = orderIdx++;

        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_PROTOCOL, &pl.protocol);
        if (pl.protocol != GHOSTTY_IMAGE_PROTOCOL_KITTY) {
            continue;
        }
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_ID, &pl.imageId);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_GENERATION, &pl.imageGeneration);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_LAYER, &pl.layer);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_Z, &pl.z);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_COL, &pl.viewportCol);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_ROW, &pl.viewportRow);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_GRID_COLS, &pl.gridCols);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_GRID_ROWS, &pl.gridRows);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_X, &pl.cellOffsetX);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_Y, &pl.cellOffsetY);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_WIDTH, &pl.pixelWidth);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_HEIGHT, &pl.pixelHeight);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_X, &pl.sourceX);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_Y, &pl.sourceY);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_WIDTH, &pl.sourceWidth);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_HEIGHT, &pl.sourceHeight);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_KITTY_PLACEMENT_ID, &pl.placementId);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_KITTY_KIND, &pl.kittyKind);

        if (pl.imageId == 0 || pl.pixelWidth == 0 || pl.pixelHeight == 0 ||
            pl.sourceWidth == 0 || pl.sourceHeight == 0) {
            continue;
        }

        const qreal dstX = static_cast<qreal>(m_padX) +
                           static_cast<qreal>(pl.viewportCol) * static_cast<qreal>(m_cellWidth) +
                           static_cast<qreal>(pl.cellOffsetX) * scaleX;
        const qreal dstY = static_cast<qreal>(m_padY) +
                           static_cast<qreal>(pl.viewportRow) * static_cast<qreal>(m_cellHeight) +
                           static_cast<qreal>(pl.cellOffsetY) * scaleY;
        const qreal dstW = static_cast<qreal>(pl.pixelWidth) * scaleX;
        const qreal dstH = static_cast<qreal>(pl.pixelHeight) * scaleY;
        pl.dstRect = QRectF(dstX, dstY, dstW, dstH);

        if (pl.kittyKind == GHOSTTY_RENDER_STATE_KITTY_PLACEMENT_KIND_VIRTUAL &&
            pl.gridCols > 0 && pl.gridRows > 0) {
            const QRectF cellBox(
                static_cast<qreal>(m_padX) + static_cast<qreal>(pl.viewportCol) * static_cast<qreal>(m_cellWidth),
                static_cast<qreal>(m_padY) + static_cast<qreal>(pl.viewportRow) * static_cast<qreal>(m_cellHeight),
                static_cast<qreal>(pl.gridCols) * static_cast<qreal>(m_cellWidth),
                static_cast<qreal>(pl.gridRows) * static_cast<qreal>(m_cellHeight));
            pl.hitRect = pl.dstRect.united(cellBox);
        } else {
            pl.hitRect = pl.dstRect;
        }

        if (kg) {
            ensureKittyTexture(kg, pl.imageId, pl.imageGeneration);
        }
        m_visiblePlacements.push_back(pl);
    }

    std::stable_sort(m_visiblePlacements.begin(), m_visiblePlacements.end(),
                     [](const VisibleImagePlacement &a, const VisibleImagePlacement &b) {
                         if (a.layer != b.layer) {
                             return static_cast<int>(a.layer) < static_cast<int>(b.layer);
                         }
                         if (a.z != b.z) {
                             return a.z < b.z;
                         }
                         return a.orderIndex < b.orderIndex;
                     });
}

void TerminalWidget::scheduleKittyAnimationTick(bool hasActiveAnim, uint64_t nowMs, uint64_t nextAnimMs) {
    if (!m_terminal || !hasActiveAnim || m_visiblePlacements.empty()) {
        m_kittyAnimTimer.stop();
        return;
    }
    const qint64 waitMs = std::clamp<qint64>(
        static_cast<qint64>(nextAnimMs) - static_cast<qint64>(nowMs), 8, 60000);
    m_kittyAnimTimer.start(static_cast<int>(waitMs));
}

void TerminalWidget::drawImagePlacementsLayer(QPainter &p, GhosttyImageLayer layer) {
    if (m_visiblePlacements.empty()) {
        return;
    }

    bool anyInLayer = false;
    for (const VisibleImagePlacement &pl : m_visiblePlacements) {
        if (pl.layer == layer) {
            anyInLayer = true;
            break;
        }
    }
    if (!anyInLayer) {
        return;
    }

    const QRectF gridClip = viewportGridRect();
    const qreal dpr = std::max(1.0, devicePixelRatioF());

    p.save();
    p.setClipRect(gridClip);

    for (const VisibleImagePlacement &pl : m_visiblePlacements) {
        if (pl.layer != layer) {
            continue;
        }
        auto texIt = m_textureCache.constFind(pl.imageGeneration);
        if (texIt == m_textureCache.constEnd()) {
            continue;
        }
        const QImage &tex = texIt->premulImage;
        if (tex.isNull()) {
            continue;
        }

        const QRectF srcRect(static_cast<qreal>(pl.sourceX),
                             static_cast<qreal>(pl.sourceY),
                             static_cast<qreal>(pl.sourceWidth),
                             static_cast<qreal>(pl.sourceHeight));
        const qreal devDstW = pl.dstRect.width() * dpr;
        const qreal devDstH = pl.dstRect.height() * dpr;
        const bool crispPixelArt = (texIt->pixelWidth <= 32 && texIt->pixelHeight <= 32 &&
                                    devDstW >= srcRect.width() * 2.0 && devDstH >= srcRect.height() * 2.0);
        p.setRenderHint(QPainter::SmoothPixmapTransform, !crispPixelArt);
        p.drawImage(pl.dstRect, tex, srcRect);
    }

    p.restore();
}

TerminalWidget::HoveredImageInfo TerminalWidget::resolveImageAt(const QPointF &pos) const {
    if (m_visiblePlacements.empty()) {
        return {};
    }
    const QRectF gridClip = viewportGridRect();
    if (!gridClip.contains(pos)) {
        return {};
    }

    const VisibleImagePlacement *hit = nullptr;
    for (auto it = m_visiblePlacements.rbegin(); it != m_visiblePlacements.rend(); ++it) {
        const QRectF clipped = it->hitRect.intersected(gridClip);
        if (!clipped.isEmpty() && clipped.contains(pos)) {
            hit = &(*it);
            break;
        }
    }
    if (!hit) {
        return {};
    }

    HoveredImageInfo info;
    info.imageId = hit->imageId;
    info.placementId = hit->placementId;
    info.kittyKind = hit->kittyKind;

    auto texIt = m_textureCache.constFind(hit->imageGeneration);
    if (texIt != m_textureCache.constEnd()) {
        info.sourcePixelWidth = texIt->pixelWidth;
        info.sourcePixelHeight = texIt->pixelHeight;
    } else {
        info.sourcePixelWidth = static_cast<int>(hit->sourceWidth);
        info.sourcePixelHeight = static_cast<int>(hit->sourceHeight);
    }

    if (hit->kittyKind == GHOSTTY_RENDER_STATE_KITTY_PLACEMENT_KIND_VIRTUAL) {
        QRectF united = hit->hitRect.intersected(gridClip);
        for (const VisibleImagePlacement &pl : m_visiblePlacements) {
            if (pl.kittyKind != GHOSTTY_RENDER_STATE_KITTY_PLACEMENT_KIND_VIRTUAL ||
                pl.imageId != hit->imageId ||
                pl.placementId != hit->placementId) {
                continue;
            }
            if (hit->placementId == 0 &&
                (pl.viewportCol != hit->viewportCol || pl.gridCols != hit->gridCols)) {
                continue;
            }
            united = united.united(pl.hitRect.intersected(gridClip));
        }
        info.unionRect = united;
    } else {
        info.unionRect = hit->dstRect.intersected(gridClip);
    }
    return info;
}

QImage TerminalWidget::kittyImageById(uint32_t imageId) const {
    if (!m_terminal || imageId == 0) {
        return {};
    }
    for (auto it = m_textureCache.constBegin(); it != m_textureCache.constEnd(); ++it) {
        if (it->imageId == imageId && !it->premulImage.isNull()) {
            return it->premulImage.convertToFormat(QImage::Format_RGBA8888);
        }
    }
    GhosttyKittyGraphics kg = nullptr;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &kg) != GHOSTTY_SUCCESS || !kg) {
        return {};
    }
    auto *mutableSelf = const_cast<TerminalWidget *>(this);
    const CachedKittyTexture *tex = mutableSelf->ensureKittyTexture(kg, imageId, 0);
    return (tex && !tex->premulImage.isNull())
               ? tex->premulImage.convertToFormat(QImage::Format_RGBA8888)
               : QImage();
}

bool TerminalWidget::copyKittyImageToClipboard(uint32_t imageId) const {
    const QImage img = kittyImageById(imageId);
    if (img.isNull()) {
        return false;
    }
    QClipboard *cb = QApplication::clipboard();
    if (!cb) {
        return false;
    }
    cb->setImage(img, QClipboard::Clipboard);
    return true;
}

bool TerminalWidget::saveKittyImageToFile(uint32_t imageId, const QString &filePath) const {
    if (filePath.isEmpty()) {
        return false;
    }
    const QImage img = kittyImageById(imageId);
    if (img.isNull()) {
        return false;
    }
    return img.save(filePath);
}

void TerminalWidget::inspectKittyImage(uint32_t imageId) {
    const QImage img = kittyImageById(imageId);
    if (img.isNull()) {
        return;
    }
    QWidget *hostWindow = window();
    if (!hostWindow) {
        hostWindow = this;
    }
    if (auto *existing = hostWindow->findChild<QWidget *>(QStringLiteral("imagePreviewLightbox"))) {
        existing->close();
    }
    auto *lightbox = new SolarForgeImageLightbox(img, imageId, this, hostWindow);
    lightbox->show();
    lightbox->raise();
    lightbox->setFocus(Qt::PopupFocusReason);
}

void TerminalWidget::enqueueOsc1337ImageSequence(const uint8_t *content, size_t len) {
    if (!content || len < 11) {
        return;
    }
    const QByteArray raw = QByteArray::fromRawData(reinterpret_cast<const char *>(content),
                                                   static_cast<qsizetype>(len));
    if (!raw.startsWith("1337;")) {
        return;
    }
    const QByteArray afterCode = raw.mid(5);
    if (afterCode.size() < 6 || afterCode.left(5).toLower() != "file=") {
        return;
    }

    const qsizetype colonIdx = afterCode.indexOf(':', 5);
    if (colonIdx < 5 || colonIdx + 1 >= afterCode.size()) {
        return;
    }

    const QByteArray argsPart = afterCode.mid(5, colonIdx - 5);
    const QByteArray b64Part = afterCode.mid(colonIdx + 1);

    bool isInline = false;
    bool preserveAspect = true;
    bool doNotMoveCursor = false;
    QByteArray widthSpec;
    QByteArray heightSpec;

    for (const QByteArray &kv : argsPart.split(';')) {
        const qsizetype eq = kv.indexOf('=');
        if (eq <= 0) {
            continue;
        }
        const QByteArray k = kv.left(eq).trimmed();
        const QByteArray v = kv.mid(eq + 1).trimmed();
        if (k == "inline") {
            isInline = (v == "1");
        } else if (k == "width") {
            widthSpec = v;
        } else if (k == "height") {
            heightSpec = v;
        } else if (k == "preserveAspectRatio") {
            preserveAspect = (v != "0");
        } else if (k == "doNotMoveCursor") {
            doNotMoveCursor = (v == "1");
        }
    }
    if (!isInline) {
        return;
    }

    const QByteArray decodedBytes = QByteArray::fromBase64(b64Part);
    if (decodedBytes.isEmpty()) {
        return;
    }

    QBuffer buf;
    buf.setData(decodedBytes);
    if (!buf.open(QIODevice::ReadOnly)) {
        return;
    }
    QImageReader reader(&buf);
    reader.setAllocationLimit(256);
    QImage img = reader.read();
    if (img.isNull() || img.width() <= 0 || img.height() <= 0 ||
        img.width() > 16384 || img.height() > 16384 ||
        static_cast<uint64_t>(img.width()) * static_cast<uint64_t>(img.height()) > 64ULL * 1024ULL * 1024ULL) {
        return;
    }
    if (img.format() != QImage::Format_RGBA8888) {
        img = img.convertToFormat(QImage::Format_RGBA8888);
    }
    if (img.isNull()) {
        return;
    }

    auto parseDimCells = [&](const QByteArray &spec, int gridMax, int devCellPx) -> uint32_t {
        const QByteArray s = spec.trimmed().toLower();
        if (s.isEmpty() || s == "auto") {
            return 0;
        }
        if (s.endsWith("px")) {
            bool ok = false;
            const int px = s.left(s.size() - 2).toInt(&ok);
            if (!ok || px <= 0) {
                return 0;
            }
            return static_cast<uint32_t>(std::clamp((px + std::max(1, devCellPx) - 1) / std::max(1, devCellPx), 1, 1000));
        }
        if (s.endsWith('%')) {
            bool ok = false;
            const int pct = s.left(s.size() - 1).toInt(&ok);
            if (!ok || pct <= 0) {
                return 0;
            }
            return static_cast<uint32_t>(std::clamp((std::max(1, gridMax) * pct + 99) / 100, 1, 1000));
        }
        bool ok = false;
        const int cells = s.toInt(&ok);
        return (ok && cells > 0) ? static_cast<uint32_t>(std::clamp(cells, 1, 1000)) : 0U;
    };

    const int devCw = deviceCellWidth();
    const int devCh = deviceCellHeight();
    uint32_t reqCols = parseDimCells(widthSpec, m_cols, devCw);
    uint32_t reqRows = parseDimCells(heightSpec, m_rows, devCh);

    if (preserveAspect && reqCols > 0 && reqRows > 0) {
        const double boxPxW = static_cast<double>(reqCols) * static_cast<double>(devCw);
        const double boxPxH = static_cast<double>(reqRows) * static_cast<double>(devCh);
        const double imgAspect = static_cast<double>(img.width()) / static_cast<double>(img.height());
        if (boxPxW / boxPxH > imgAspect) {
            reqCols = static_cast<uint32_t>(std::max(1, static_cast<int>(std::lround((boxPxH * imgAspect) / devCw))));
        } else {
            reqRows = static_cast<uint32_t>(std::max(1, static_cast<int>(std::lround((boxPxW / imgAspect) / devCh))));
        }
    }

    const size_t rowBytes = static_cast<size_t>(img.width()) * 4ULL;
    QByteArray tightRgba(static_cast<qsizetype>(rowBytes * static_cast<size_t>(img.height())), Qt::Uninitialized);
    if (static_cast<size_t>(img.bytesPerLine()) == rowBytes) {
        std::memcpy(tightRgba.data(), img.constBits(), static_cast<size_t>(tightRgba.size()));
    } else {
        for (int y = 0; y < img.height(); ++y) {
            std::memcpy(tightRgba.data() + static_cast<qsizetype>(static_cast<size_t>(y) * rowBytes),
                        img.constScanLine(y),
                        rowBytes);
        }
    }

    const QByteArray rgbaB64 = tightRgba.toBase64();
    const uint32_t synthId = 0xF0000000U | (++m_nextOsc1337ImageSeq & 0x0FFFFFFFU);

    constexpr qsizetype kChunkSize = 4096;
    QByteArray apcStream;
    apcStream.reserve(rgbaB64.size() + 128);

    for (qsizetype offset = 0; offset < rgbaB64.size(); offset += kChunkSize) {
        const QByteArray slice = rgbaB64.mid(offset, kChunkSize);
        const bool more = (offset + kChunkSize) < rgbaB64.size();
        if (offset == 0) {
            apcStream.append("\x1b_Ga=T,f=32,s=");
            apcStream.append(QByteArray::number(img.width()));
            apcStream.append(",v=");
            apcStream.append(QByteArray::number(img.height()));
            apcStream.append(",i=");
            apcStream.append(QByteArray::number(synthId));
            apcStream.append(",q=2");
            if (reqCols > 0) {
                apcStream.append(",c=");
                apcStream.append(QByteArray::number(reqCols));
            }
            if (reqRows > 0) {
                apcStream.append(",r=");
                apcStream.append(QByteArray::number(reqRows));
            }
            if (doNotMoveCursor) {
                apcStream.append(",C=1");
            }
            apcStream.append(more ? ",m=1;" : ",m=0;");
        } else {
            apcStream.append(more ? "\x1b_Gm=1;" : "\x1b_Gm=0;");
        }
        apcStream.append(slice);
        apcStream.append("\x1b\\");
    }
    m_pendingOsc1337Seqs.push_back(std::move(apcStream));
}

