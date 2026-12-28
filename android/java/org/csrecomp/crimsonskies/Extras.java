package org.csrecomp.crimsonskies;

import android.content.Context;
import android.content.SharedPreferences;
import java.util.List;

/** The start screen's switch for the downloaded content. The game reads it when it starts (--option). */
final class Extras {
    private Extras() {}

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("extras", Context.MODE_PRIVATE);
    }

    static boolean campaignPlanes(Context c) {
        return prefs(c).getBoolean("campaign_planes", false);
    }

    static void setCampaignPlanes(Context c, boolean on) {
        prefs(c).edit().putBoolean("campaign_planes", on).apply();
    }

    static void addArguments(Context c, List<String> args) {
        args.add("--option");
        args.add("campaign_planes=" + (campaignPlanes(c) ? "1" : "0"));
    }
}
