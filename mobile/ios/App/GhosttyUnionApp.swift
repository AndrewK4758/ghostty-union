import SwiftUI

@main
struct GhosttyUnionApp: App {
    @StateObject private var viewModel = AppDependencies.makeSessionViewModel()

    var body: some Scene {
        WindowGroup {
            Group {
                switch viewModel.snapshot.status {
                case .disconnected, .authError:
                    HostSwitcherView(viewModel: viewModel, isSheet: false)
                default:
                    SessionView(viewModel: viewModel)
                }
            }
            .preferredColorScheme(.dark)
            .tint(.solarAccent)
        }
    }
}
