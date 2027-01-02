import SwiftUI

extension Color {
    static let solarAccent = Color(red: 1.0, green: 0.827, blue: 0.0)
    static let bgDeep = Color(red: 0.067, green: 0.075, blue: 0.094)
    static let bgSurface = Color(red: 0.102, green: 0.118, blue: 0.153)
    static let borderSubtle = Color(red: 0.204, green: 0.243, blue: 0.322)

    init(argb: UInt32) {
        let a = Double((argb >> 24) & 0xFF) / 255.0
        let r = Double((argb >> 16) & 0xFF) / 255.0
        let g = Double((argb >> 8) & 0xFF) / 255.0
        let b = Double(argb & 0xFF) / 255.0
        self.init(.sRGB, red: r, green: g, blue: b, opacity: a)
    }
}
