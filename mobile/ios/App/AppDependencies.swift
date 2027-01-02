import Foundation
import GhosttyUnionCore

enum AppDependencies {
    @MainActor
    static func makeSessionViewModel() -> SessionViewModel {
        let hostStore = KeychainHostStore()
        let preferences = MobilePreferencesStore()
        return SessionViewModel(
            hostStore: hostStore,
            preferences: preferences,
            stateMachineFactory: { onTransportSelected in
                let transport = FallbackRelayTransport(onTransportSelected: onTransportSelected)
                let bridge: GhosttyUnionNativeBridge? = NativeBridgeFactory.makeDefault()
                return SessionStateMachine(transportFactory: transport, nativeBridge: bridge)
            }
        )
    }
}
