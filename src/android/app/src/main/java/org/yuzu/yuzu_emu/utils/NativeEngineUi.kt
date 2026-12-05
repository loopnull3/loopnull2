// SPDX-FileCopyrightText: Copyright 2026 Hokkaido contributors
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.content.Context
import androidx.fragment.app.FragmentActivity

/**
 * The UI of the LoopNative Pack engine (GameEngine), which is Banana Native with LoopNative's changes:
 * checking, preparing and starting a game. The mainline flavor, which carries Banana Native, implements it
 * (org.yuzu.yuzu_emu.banana.BananaLauncher).
 */
interface NativeEngineUi {
    /** What Banana Native's application class did in every process. */
    fun install(context: Context)

    /** Banana Native's status for a game ("playable", "bring-up"), or null when it has no profile for it. */
    fun status(titleId: String): String?

    /** The RAM in GiB Banana Native's profile calls required for a game, 0 when it names none. */
    fun requiredRamGib(titleId: String): Double

    /** Whether this phone is in one of LoopNative's memory classes (12 GB or 8 GB). */
    fun lowMemoryPhone(context: Context): Boolean

    /** Whether the phone is in the 12 GB class and the game takes that class's memory settings. */
    fun memoryClassCovers(context: Context, titleId: String): Boolean

    /** Closes Banana Native's game process when it holds this game. Blocks up to 3 s: call it off the main thread. */
    fun closeGame(context: Context, titleId: String)

    /**
     * Why Banana Native's game process ended when the player did not stop it (Android's reason, such as running out
     * of memory) as {title, message, details for the log}, or null. Told once. Blocks up to about 6 s while Android
     * writes its exit info: call it off the main thread.
     */
    fun unexpectedEnd(context: Context): Array<String>?

    /**
     * Puts a pack that Banana Native's own app exported ([source]: its zip) into Hokkaido's packs for [titleId],
     * checked against the game in [dumpPath]. Null when it is in, else why not. Blocks: call it off the main thread.
     */
    fun importPack(context: Context, source: java.io.File, titleId: String, dumpPath: String?): String?

    /** Whether the game has one of Banana Native's game options ([option]: a GameEngine.GameOption's id). */
    fun hasOption(titleId: String, option: Int): Boolean

    fun option(context: Context, titleId: String, option: Int): Boolean

    /** Sets a game option; it takes effect at the game's next start. */
    fun setOption(context: Context, titleId: String, option: Int, on: Boolean)

    /** The game's own switches for Banana Native's host (KEY=VALUE, one a line), "" when it has none: a diagnostic. */
    fun extraEnvironment(context: Context, titleId: String): String

    /** Sets them; from the game's next start they win over its other settings. */
    fun setExtraEnvironment(context: Context, titleId: String, lines: String)

    /**
     * Starts the game in Banana Native, preparing it first when it needs that, with Hokkaido's GPU driver for it
     * ([driverZip]: a driver zip, empty for the system's), Hokkaido's save folder ([saveDir], shared by both
     * engines) and the render size of Hokkaido's resolution scale ([window]: "<width>x<height>" or "original");
     * [emulate] plays it in Hokkaido instead.
     */
    fun launch(
        activity: FragmentActivity,
        gamePath: String,
        title: String,
        driverZip: String,
        saveDir: String,
        window: String,
        emulate: () -> Unit
    )

    /**
     * Translates every shader of a game Banana Native has prepared, so its scenes don't wait for shaders while it
     * plays. The arguments are [launch]'s, for the start offered when it is done.
     */
    fun prepareShaders(
        activity: FragmentActivity,
        gamePath: String,
        title: String,
        driverZip: String,
        saveDir: String,
        window: String,
        emulate: () -> Unit
    )
}
