package org.csrecomp.crimsonskies;

import android.content.Context;
import android.content.SharedPreferences;
import java.util.List;

/** The start screen's cheat switches. The game reads them when it starts (--option, src/linux/game_info_linux.cpp). */
final class Cheats {
    static final String[] KEYS = {
        "cheat_health", "cheat_ammo", "cheat_boost", "cheat_planes", "cheat_money", "cheat_tokens"};
    static final String[] NAMES = {
        "Unlimited health", "Unlimited ammo", "Unlimited boost", "All planes", "Unlimited money",
        "Unlimited upgrade tokens"};

    private Cheats() {}

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("cheats", Context.MODE_PRIVATE);
    }

    static boolean on(Context c, String key) {
        return prefs(c).getBoolean(key, false);
    }

    static void set(Context c, String key, boolean on) {
        prefs(c).edit().putBoolean(key, on).apply();
    }

    /** Every switch, off ones too: a value left in a settings file does not override the screen. */
    static void addArguments(Context c, List<String> args) {
        for (String key : KEYS) {
            args.add("--option");
            args.add(key + (on(c, key) ? "=1" : "=0"));
        }
    }
}
