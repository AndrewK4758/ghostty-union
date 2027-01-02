package com.ghosttyunion.android.viewmodel

import com.ghosttyunion.android.input.CommandHistoryState
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.input.StickyAltState
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.NotificationSettings
import com.ghosttyunion.android.storage.TerminalDisplaySettings

data class SessionUiState(
    val snapshot: SessionUiSnapshot = SessionUiSnapshot(),
    val savedHosts: List<PairedHostProfile> = emptyList(),
    val ctrlState: StickyCtrlState = StickyCtrlState.OFF,
    val altState: StickyAltState = StickyAltState.OFF,
    val quickKeyStripConfig: QuickKeyStripConfig = QuickKeyStripConfig.defaultConfig(),
    val commandHistory: CommandHistoryState = CommandHistoryState(),
    val recordCommandHistory: Boolean = MobileUiPreferences.DEFAULT_RECORD_COMMAND_HISTORY,
    val accessoryBarMode: AccessoryBarMode = AccessoryBarMode.KEYS,
    val pairingError: String? = null,
    val composerDraft: String? = null,
    val allowScreenshots: Boolean = MobileUiPreferences.DEFAULT_ALLOW_SCREENSHOTS,
    val displaySettings: TerminalDisplaySettings = TerminalDisplaySettings(),
    val notificationSettings: NotificationSettings = NotificationSettings(),
    val bufferedPromptMode: Boolean = MobileUiPreferences.DEFAULT_BUFFERED_PROMPT_MODE,
    val zoomFactor: Float = 1f
)
