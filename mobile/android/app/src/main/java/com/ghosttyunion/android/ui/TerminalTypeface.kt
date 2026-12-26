package com.ghosttyunion.android.ui

import android.content.Context
import android.content.res.AssetManager
import android.graphics.Typeface

/**
 * Loaded terminal typeface pair.
 *
 * When [hasNativeBold] is true, [bold] is the real bold font face and callers should keep
 * `isFakeBoldText = false` to avoid synthetic stroke thickening blur.
 */
data class TerminalTypefaceSet(
    val regular: Typeface?,
    val bold: Typeface?,
    val hasNativeBold: Boolean
) {
    companion object {
        fun systemFallback(): TerminalTypefaceSet {
            val base = Typeface.MONOSPACE
            val bold = base?.let {
                try {
                    Typeface.create(it, Typeface.BOLD)
                } catch (_: Exception) {
                    it
                }
            }
            return TerminalTypefaceSet(
                regular = base,
                bold = bold,
                hasNativeBold = false
            )
        }
    }
}

object TerminalTypeface {
    const val REGULAR_ASSET_PATH = "fonts/FiraCodeNerdFontMono-Regular.ttf"
    const val BOLD_ASSET_PATH = "fonts/FiraCodeNerdFontMono-Bold.ttf"

    @Volatile
    private var cached: TerminalTypefaceSet? = null

    fun load(context: Context): TerminalTypefaceSet {
        cached?.let { return it }
        val appAssets = context.applicationContext?.assets ?: context.assets ?: return TerminalTypefaceSet.systemFallback()
        return load(appAssets)
    }

    fun load(assets: AssetManager): TerminalTypefaceSet {
        cached?.let { return it }
        return synchronized(this) {
            cached?.let { return it }
            val loaded = try {
                val regular = Typeface.createFromAsset(assets, REGULAR_ASSET_PATH)
                    ?: return TerminalTypefaceSet.systemFallback()
                val nativeBold = try {
                    Typeface.createFromAsset(assets, BOLD_ASSET_PATH)
                } catch (_: Exception) {
                    null
                }
                if (nativeBold != null) {
                    TerminalTypefaceSet(
                        regular = regular,
                        bold = nativeBold,
                        hasNativeBold = true
                    )
                } else {
                    val synthBold = try {
                        Typeface.create(regular, Typeface.BOLD) ?: regular
                    } catch (_: Exception) {
                        regular
                    }
                    TerminalTypefaceSet(
                        regular = regular,
                        bold = synthBold,
                        hasNativeBold = false
                    )
                }
            } catch (_: Exception) {
                return TerminalTypefaceSet.systemFallback()
            }
            cached = loaded
            loaded
        }
    }
}
