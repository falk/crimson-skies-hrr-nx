package org.csrecomp.crimsonskies;

import android.content.Context;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.IOException;

/**
 * Where the player's disc image is: the file they picked (read where it is, never copied), else game.iso in the app's
 * files folder.
 */
final class DiscSource {
    private static final String PREFS = "disc";
    private static final String KEY = "uri";

    private DiscSource() {}

    static void remember(Context c, Uri uri) {
        // the permission of the file picked before is given back
        String old = picked(c);
        if (old != null && !old.equals(uri.toString())) {
            try {
                c.getContentResolver().releasePersistableUriPermission(Uri.parse(old),
                        android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException e) {
                // already gone
            }
        }
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY, uri.toString()).apply();
    }

    private static String picked(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY, null);
    }

    static boolean chosen(Context c) {
        return picked(c) != null || new File(c.getExternalFilesDir(null), "game.iso").isFile();
    }

    /** A descriptor of the disc image; null when none was chosen. The caller closes or detaches it. */
    static ParcelFileDescriptor open(Context c) throws IOException {
        String uri = picked(c);
        if (uri != null) {
            try {
                ParcelFileDescriptor fd = c.getContentResolver().openFileDescriptor(Uri.parse(uri), "r");
                if (fd == null) throw new IOException("no descriptor");
                return fd;
            } catch (SecurityException | IllegalArgumentException e) {
                throw new IOException(e);
            }
        }
        File own = new File(c.getExternalFilesDir(null), "game.iso");
        return own.isFile() ? ParcelFileDescriptor.open(own, ParcelFileDescriptor.MODE_READ_ONLY) : null;
    }
}
