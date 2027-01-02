import SwiftUI
import GhosttyUnionCore
#if os(iOS) && canImport(QuickLook)
import QuickLook
#endif

struct TerminalCanvasView: View {
    let frame: RenderFrame
    @Binding var zoomScale: CGFloat
    let onCopyAll: () -> Void
    let onDetectFileLink: (String?) -> Void
    @State private var baseZoom: CGFloat = 1.0

    var body: some View {
        GeometryReader { geo in
            let cols = max(1, CGFloat(frame.cols))
            let rows = max(1, CGFloat(frame.rows))
            let cellW = max(5, (geo.size.width / cols) * zoomScale)
            let cellH = max(10, min(geo.size.height / rows, cellW * 2.0))
            let font = Font.system(size: cellW * 1.45, design: .monospaced)

            Canvas { context, size in
                context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(Color(argb: frame.defaultBgArgb)))

                for cell in frame.cells {
                    let x = CGFloat(cell.col) * cellW
                    let y = CGFloat(cell.row) * cellH
                    if cell.bgArgb != frame.defaultBgArgb {
                        let rect = CGRect(x: x, y: y, width: cellW * CGFloat(cell.spanCols), height: cellH)
                        context.fill(Path(rect), with: .color(Color(argb: cell.bgArgb)))
                    }
                    if !cell.text.isEmpty {
                        let text = Text(cell.text).font(font).foregroundColor(Color(argb: cell.fgArgb))
                        context.draw(text, at: CGPoint(x: x, y: y), anchor: .topLeading)
                    }
                }

                if frame.cursorVisible {
                    let cx = CGFloat(frame.cursorX) * cellW
                    let cy = CGFloat(frame.cursorY) * cellH
                    let rect = CGRect(x: cx, y: cy, width: cellW, height: cellH)
                    context.fill(Path(rect), with: .color(Color(argb: frame.cursorArgb).opacity(0.65)))
                }
            }
            .gesture(
                SpatialTapGesture()
                    .onEnded { value in
                        let col = min(max(0, Int(value.location.x / cellW)), max(0, Int(frame.cols) - 1))
                        let row = min(max(0, Int(value.location.y / cellH)), max(0, Int(frame.rows) - 1))
                        onDetectFileLink(TerminalFileLinkDetector.extractFilePathAt(frame: frame, col: col, row: row))
                    }
            )
            .gesture(
                MagnificationGesture()
                    .onChanged { value in zoomScale = min(max(baseZoom * value, 0.7), 3.0) }
                    .onEnded { _ in baseZoom = zoomScale }
            )
            .onLongPressGesture(perform: onCopyAll)
        }
    }
}

#if os(iOS) && canImport(QuickLook)
struct QuickLookPreviewView: UIViewControllerRepresentable {
    let url: URL

    func makeCoordinator() -> Coordinator {
        Coordinator(url: url)
    }

    func makeUIViewController(context: Context) -> QLPreviewController {
        let controller = QLPreviewController()
        controller.dataSource = context.coordinator
        return controller
    }

    func updateUIViewController(_ uiViewController: QLPreviewController, context: Context) {
        context.coordinator.url = url
        uiViewController.reloadData()
    }

    final class Coordinator: NSObject, QLPreviewControllerDataSource {
        var url: URL

        init(url: URL) {
            self.url = url
        }

        func numberOfPreviewItems(in controller: QLPreviewController) -> Int {
            1
        }

        func previewController(_ controller: QLPreviewController, previewItemAt index: Int) -> QLPreviewItem {
            url as NSURL
        }
    }
}
#endif
