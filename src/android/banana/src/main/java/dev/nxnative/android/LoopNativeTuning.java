// SPDX-FileCopyrightText: Copyright 2026 LoopNative contributors
// SPDX-License-Identifier: GPL-3.0-or-later

package dev.nxnative.android;

import android.app.ActivityManager;
import android.content.Context;

/**
 * LoopNative's changes to how Banana Native starts a game, by phone. Banana Native asks for a phone of 12 GB or
 * more; its low-RAM class (vka_lowram.h, Prefs.lowRam) is "12 GB or less". LoopNative adds a class below it for
 * 8 GB phones (the Galaxy Z Flip5), where a game only stays alive with every memory saving on from its first start.
 * The settings are Banana Native's own (Game settings and Advanced rows): set once, so what the player changes stays.
 */
public final class LoopNativeTuning {
    private LoopNativeTuning() {}

    /** Raised when the starting settings change, so a game takes the new ones once. */
    private static final int VERSION = 6;
    private static final long GIB = 1L << 30;
    /** An 8 GB phone reports about 7.3 to 7.6 GiB; a 12 GB one about 11. */
    private static final long EIGHT_GB_CLASS_MAX = GIB * 17 / 2;
    /** The largest render the 8 GB class starts with. */
    private static final int EIGHT_GB_MAX_WIDTH = 1280, EIGHT_GB_MAX_HEIGHT = 720;

    public static long memTotal(Context c) {
        ActivityManager am = (ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE);
        if (am == null) return 0;
        ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(m);
        return m.totalMem;
    }

    public static boolean eightGbClass(long memTotal) {
        return memTotal > 0 && memTotal <= EIGHT_GB_CLASS_MAX;
    }

    /** Banana Native's own low-RAM class: MemTotal of 12 GiB or less (vka_lowram.h), above the 8 GB class. */
    public static boolean twelveGbClass(long memTotal) {
        return memTotal > EIGHT_GB_CLASS_MAX && memTotal <= 12 * GIB;
    }

    /** Whether this phone is in a memory class (12 GB or 8 GB): Banana Native is tested on 16 GB phones. */
    public static boolean lowMemoryPhone(Context c) {
        long total = memTotal(c);
        return eightGbClass(total) || twelveGbClass(total);
    }

    /**
     * The memory class: a profile's low_ram_place_part_mb (dm/games/README.md), given to every game through the
     * switch that overrides it. Memory pools of 256 MiB or more are placed by parts instead of whole; upstream
     * measured the placed memory of Fire Emblem Fortune's Weave going from 887 to 553 MiB with it on an 11 GiB phone,
     * and Hokkaido sets it for Ocarina of Time on phones of 12 GB or less.
     *
     * The texture cache keeps its measured limit (vka_texlimit.h): what the phone can hold now, the scene's working
     * set never taken back. A fixed DM_VK_IMG_LIMIT_MB replaces that guard too, and a limit under a game's working
     * set uploads its textures again every frame (docs/reference/memory.md "Texture cache thrash").
     *
     * Not in the class: the smaller total memory a game is told (low_ram_app_pool_mb, DM_APP_POOL_MB), which earlier
     * versions set to 5632 and 4096 MiB. A game sizes its heap from that total once, at startup, and Mario Kart World
     * then takes one 7.04 GiB block from it: with 5632 MiB reported the heap was 3.97 GiB, the block was refused and
     * the game crashed in nnMain (a write to 0x10 at main+0x5dd3ac, Galaxy S26). It fits from 8773 MiB up, so the
     * report saves that game nothing. The key stays what upstream made it: a value measured for one game.
     *
     * The 8 GB class also spreads a texture cache prune over frames (DM_VK_PRUNE_MS 3: at most 3 ms of the replay thread a frame). Strong caps the cache
     * at a sixth of RAM, so it reaches its limit often, and a prune made in one call held a frame for 0.8-1.2 s once a lap: Mario Kart World on an AYN
     * Odin 2 (Snapdragon 8 Gen 2, the Flip5's chip; Turnip, aarch64 Linux). With 3, no frame was held in two races (docs/reference/memory.md "A texture
     * cache prune that holds one frame for a second"). Not measured on Android or on Qualcomm's driver.
     */
    private static final String[] MEMORY_CLASS_ROWS = {"DM_VK_PLACE_PART_MB", "DM_VK_PRUNE_MS"};
    private static final String[] TWELVE_GB_VALUES = {"256", null};
    private static final String[] EIGHT_GB_VALUES = {"256", "3"};
    /** The profile with low-RAM keys of its own for the 12 GB class (Banana Native v0.3.51). */
    private static final String FIRE_EMBLEM = "04007EF01F8AE000";

    /** The game whose profile keeps soft textures on (game.tsv tex_soft on, Banana Native v0.3.51). */
    private static final String MARIO_KART_WORLD = "0400C3F00006E000";

    private static final String OCARINA_OF_TIME = "0400486024DEC000";
    /** Ocarina of Time's Resolution Balanced (game.tsv res_preset medium: a fixed 1280x720 scene in a 1920x1080 window) and the window of its Quality. */
    private static final String BALANCED = "medium", QUALITY_WINDOW = "1920x1080";

    /**
     * Ocarina of Time's 3D scene on a phone above the 8 GB class: Balanced where the window Hokkaido gives is 1920x1080 and the player chose no Resolution,
     * which starts the game at Quality, the game's own dynamic resolution. On the Galaxy S26 (RADV, log of 2026-12-01) that lowered the scene in play from
     * 1440x810 to 854x480 ("NDSR upscaler replaced by SGSR 1: 854x480 -> 1920x1080") at 26-30 ms of GPU time a frame, while upstream measured the scene's
     * size to be a small part of this game's GPU time (Adreno 840: Castle Town 34-37 ms at 854x480 against 38-41 at 1440x810, Kokiri Forest the same at
     * Balanced as at Quality; dm/games/0400486024DEC000/README.md). Not measured on the S26. The preset is marked as LoopNative's: one the player picks
     * stays theirs, and once Hokkaido's window is another size the preset is taken back, so that window applies again.
     */
    private static void ocarinaScene(Context c, String id) {
        if (!OCARINA_OF_TIME.equalsIgnoreCase(id)) return;
        String mark = "loopnative_res_preset_" + id, stored = Prefs.resPreset(c, id);
        boolean ours = Prefs.of(c).getBoolean(mark, false);
        if (ours && !BALANCED.equals(stored)) {   // the player picked another Resolution since
            Prefs.of(c).edit().remove(mark).commit();
            return;
        }
        if (!ours && !stored.isEmpty()) return;
        boolean want = !eightGbClass(memTotal(c)) && QUALITY_WINDOW.equals(Prefs.gameWindow(c, id));
        if (want == ours) return;
        Prefs.resPreset(c, id, want ? BALANCED : null);
        Prefs.of(c).edit().putBoolean(mark, want).commit();
    }

    /**
     * Ocarina of Time on a phone above the 8 GB class: soft textures leave out one level with RAM saver Strong too (the Advanced row DM_VK_TEX_SOFT_LEVELS 1;
     * Strong's own is 2), set once. A level out keeps a quarter of a texture's bytes, two a sixteenth: on the Galaxy S26 with Strong (log of 2026-12-01) 512
     * soft textures left out 438.7 MiB and were drawn from a quarter of their size; with one level they keep half of it for about 88 MiB more at that count.
     */
    private static void ocarinaTextures(Context c, String id) {
        if (!OCARINA_OF_TIME.equalsIgnoreCase(id) || eightGbClass(memTotal(c))) return;
        if (AdvancedSettings.own(c, "DM_VK_TEX_SOFT_LEVELS", id) == null) AdvancedSettings.set(c, "DM_VK_TEX_SOFT_LEVELS", id, "1");
    }

    /**
     * Mario Kart World on the 8 GB class starts at Frame rate cap 30, set once; a cap the player chose stays. Its races are recording-bound on the CPU
     * (upstream: the replay's recording, not the GPU, sets the frame) and run 23.6-30 fps on an Adreno 740 (Tab S9, issue #215), so the game's own
     * controller switches between one and two 1/60 s steps frame by frame. At 30 the host holds the game's own 30 fps mode: two steps a frame at full
     * speed (hle_fpslock.c steps_tick), and the replay thread idles part of each frame instead of running at the clocks heat leaves it. Not measured on
     * a Flip5.
     */
    private static void marioKartCap(Context c, String id) {
        if (!MARIO_KART_WORLD.equalsIgnoreCase(id) || !eightGbClass(memTotal(c)) || Prefs.ownFpsCap(c, id)) return;
        Prefs.fpsCap(c, id, 30);
    }

    /** Soft textures when the game's Advanced row is not set: what its profile says, and on with the RAM saver. */
    private static boolean softTexturesByDefault(Context c, String id) {
        return MARIO_KART_WORLD.equalsIgnoreCase(id) || Prefs.ramSaver(c, id);
    }

    /**
     * Soft textures as the game runs with them: its Advanced row DM_VK_TEX_SOFT, else its default. Hokkaido's
     * switch showed an unset row as off and wrote 0 when it was turned off, which holds Mario Kart World's own
     * setting (on) off.
     */
    public static boolean softTextures(Context c, String id) {
        String row = AdvancedSettings.effective(c, "DM_VK_TEX_SOFT", id);
        return row == null ? softTexturesByDefault(c, id) : "1".equals(row);
    }

    /** Soft textures on or off: the row is cleared when that is the game's default anyway, so the default keeps deciding. */
    public static void softTextures(Context c, String id, boolean on) {
        AdvancedSettings.set(c, "DM_VK_TEX_SOFT", id, on == softTexturesByDefault(c, id) ? null : on ? "1" : "0");
    }

    private static String memoryClassKey(String id) { return "loopnative_memory_class_" + id; }

    /** Whether the game takes this phone's memory class (Game properties: on unless the player turned it off). */
    public static boolean memoryClass(Context c, String id) {
        return Prefs.of(c).getBoolean(memoryClassKey(id), true);
    }

    /** Turns the game's memory class on or off; its rows change at once and act at the game's next start. */
    public static void memoryClass(Context c, String id, boolean on) {
        Prefs.of(c).edit().putBoolean(memoryClassKey(id), on).commit();
        writeMemoryClass(c, id, on);
    }

    private static void writeMemoryClass(Context c, String id, boolean on) {
        long total = memTotal(c);
        String[] values = !on ? null : eightGbClass(total) ? EIGHT_GB_VALUES
                : twelveGbClass(total) && !FIRE_EMBLEM.equalsIgnoreCase(id) ? TWELVE_GB_VALUES : null;
        // A phone above the classes, or a game with its own keys: nothing of LoopNative's stays set
        for (int i = 0; i < MEMORY_CLASS_ROWS.length; i++) AdvancedSettings.set(c, MEMORY_CLASS_ROWS[i], id, values == null ? null : values[i]);
        dropReportedTotal(c, id);
    }

    /** The reported total versions 2 and 3 set (5632 or 4096 MiB) is taken back; a value the player set stays. */
    private static void dropReportedTotal(Context c, String id) {
        String total = AdvancedSettings.own(c, "DM_APP_POOL_MB", id);
        if ("5632".equals(total) || "4096".equals(total)) AdvancedSettings.set(c, "DM_APP_POOL_MB", id, null);
    }

    /**
     * The starting settings of a game on this phone, after Hokkaido's (HokkaidoBridge.startingSettings). The 8 GB
     * class: RAM saver Strong (file-backed shader and texture pools, the texture cache at a quarter of RAM, textures
     * without their two finest levels, one background pipeline at a time) and less vegetation. Ocarina of Time's
     * RAM saver can leave holes in its terrain (seen on the Galaxy S26, where Hokkaido turns it off): on 8 GB the
     * game does not fit without it. Then the phone's memory class (writeMemoryClass), unless the player turned it off.
     * Ocarina of Time's scene is checked at every start (ocarinaScene), as it follows Hokkaido's window.
     */
    static void apply(Context c, String id) {
        ocarinaScene(c, id);
        String key = "loopnative_settings_" + id;
        int had = Prefs.of(c).getInt(key, 0);
        if (had >= VERSION) return;
        if (had < 1 && eightGbClass(memTotal(c))) {
            Prefs.ramSaver(c, id, true);
            Prefs.ramSaverStrong(c, id, true);
            Prefs.fullVegetation(c, id, false);
        }
        if (had == 2) {
            // Version 2 also fixed the texture cache at 1024 or 768 MiB: taken back, a player's own limit stays
            String limit = AdvancedSettings.own(c, "DM_VK_IMG_LIMIT_MB", id);
            if ("1024".equals(limit) || "768".equals(limit)) AdvancedSettings.set(c, "DM_VK_IMG_LIMIT_MB", id, null);
        }
        if (had < 5) ocarinaTextures(c, id);
        if (had < 6) marioKartCap(c, id);
        dropReportedTotal(c, id);
        if (memoryClass(c, id)) writeMemoryClass(c, id, true);
        Prefs.of(c).edit().putInt(key, VERSION).commit();
    }

    /**
     * The render size a game starts with: Hokkaido's resolution scale gives [window] ("&lt;width&gt;x&lt;height&gt;" or
     * "original"); the 8 GB class takes at most 1280x720, whose render targets are under half of 1920x1080's.
     */
    public static String window(long memTotal, String window) {
        if (!eightGbClass(memTotal) || window == null) return window;
        String capped = EIGHT_GB_MAX_WIDTH + "x" + EIGHT_GB_MAX_HEIGHT;
        int x = window.indexOf('x');
        if (x <= 0) return capped;   // "original": the game's own size, 1920x1080 or more
        try {
            int width = Integer.parseInt(window.substring(0, x)), height = Integer.parseInt(window.substring(x + 1));
            return width > EIGHT_GB_MAX_WIDTH || height > EIGHT_GB_MAX_HEIGHT ? capped : window;
        } catch (NumberFormatException e) {
            return capped;
        }
    }

    /**
     * The RAM in GiB a game's profile calls required (its readiness rows: "required|ram_gib|14|..."), 0 when it
     * names none. Banana Native measured these on its own engine: Mario Kart World 14, Donkey Kong Bananza 10.
     */
    public static double requiredRamGib(String reqs) {
        if (reqs == null) return 0;
        double most = 0;
        for (String row : reqs.split(";")) {
            String[] cell = row.split("\\|");
            if (cell.length < 3 || !cell[0].trim().equals("required") || !cell[1].trim().equals("ram_gib")) continue;
            try {
                most = Math.max(most, Double.parseDouble(cell[2].trim()));
            } catch (NumberFormatException e) {
                // not a number: no requirement to read
            }
        }
        return most;
    }
}
