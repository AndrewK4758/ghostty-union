package com.ghosttyunion.android

import java.io.File
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ManifestLauncherTest {
    @Test
    fun mainActivityDeclaresLauncherCategoryAndAppIcons() {
        val mainDir = File("src/main")
        val manifestFile = File(mainDir, "AndroidManifest.xml")
        assertTrue("Expected manifest at ${manifestFile.path}", manifestFile.isFile)
        val xml = manifestFile.readText()

        assertTrue(
            "MainActivity must declare android.intent.category.LAUNCHER",
            xml.contains("android.intent.category.LAUNCHER"),
        )
        assertFalse(
            "Manifest must not contain invalid CATEGORY_LAUNCHER typo",
            xml.contains("android.intent.category.CATEGORY_LAUNCHER"),
        )
        assertTrue(
            "Application must declare android:icon=@mipmap/ic_launcher",
            xml.contains("android:icon=\"@mipmap/ic_launcher\""),
        )
        assertTrue(
            "Application must declare android:roundIcon=@mipmap/ic_launcher_round",
            xml.contains("android:roundIcon=\"@mipmap/ic_launcher_round\""),
        )
        assertTrue(File(mainDir, "res/mipmap-anydpi-v26/ic_launcher.xml").isFile)
        assertTrue(File(mainDir, "res/mipmap-anydpi-v26/ic_launcher_round.xml").isFile)
        assertTrue(File(mainDir, "res/drawable/ic_launcher_background.xml").isFile)
        assertTrue(File(mainDir, "res/drawable/ic_launcher_foreground.xml").isFile)
        assertTrue(File(mainDir, "res/drawable/ic_launcher_monochrome.xml").isFile)
    }
}
