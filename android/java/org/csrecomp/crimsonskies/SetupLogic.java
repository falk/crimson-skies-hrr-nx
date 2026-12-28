package org.csrecomp.crimsonskies;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** The setup screen's logic that needs no Android (tested on the PC: android/test). */
final class SetupLogic {
    private SetupLogic() {}

    /** One "progress 0.42 text" line of the build step. */
    static final class Progress {
        final double value;
        final String text;

        Progress(double value, String text) {
            this.value = value;
            this.text = text;
        }
    }

    /** Null when the line is not a progress line. */
    static Progress parseProgress(String line) {
        if (!line.startsWith("progress ")) return null;
        int space = line.indexOf(' ', 9);
        if (space < 0) return null;
        try {
            double v = Double.parseDouble(line.substring(9, space));
            if (!(v >= 0 && v <= 1)) return null;
            return new Progress(v, line.substring(space + 1));
        } catch (NumberFormatException e) {
            return null;
        }
    }

    /** The plain-words reason the build step ends with, or null. */
    static String parseFailure(String line) {
        return line.startsWith("Setup stopped: ") ? line.substring(15) : null;
    }

    static void delete(File f) {
        // a link is removed, never followed
        File[] children = isLink(f) ? null : f.listFiles();
        if (children != null)
            for (File c : children) delete(c);
        f.delete();
    }

    private static boolean isLink(File f) {
        return java.nio.file.Files.isSymbolicLink(f.toPath());
    }

    /** Unpacks a zip into a folder; an entry that would land outside it is refused. */
    static void unzip(InputStream in, File into) throws IOException {
        String root = into.getCanonicalPath() + File.separator;
        byte[] buffer = new byte[1 << 16];
        try (ZipInputStream zip = new ZipInputStream(in)) {
            for (ZipEntry e = zip.getNextEntry(); e != null; e = zip.getNextEntry()) {
                File out = new File(into, e.getName());
                if (!out.getCanonicalPath().startsWith(root)) throw new IOException("unsafe entry " + e.getName());
                if (e.isDirectory()) {
                    if (!out.isDirectory() && !out.mkdirs()) throw new IOException("cannot make " + out);
                    continue;
                }
                File parent = out.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs()) throw new IOException("cannot make " + parent);
                try (OutputStream o = new BufferedOutputStream(new FileOutputStream(out))) {
                    for (int n = zip.read(buffer); n >= 0; n = zip.read(buffer)) o.write(buffer, 0, n);
                }
            }
        }
    }

    static String sha1(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest d = MessageDigest.getInstance("SHA-1");
            byte[] buffer = new byte[1 << 16];
            for (int n = in.read(buffer); n >= 0; n = in.read(buffer)) d.update(buffer, 0, n);
            StringBuilder s = new StringBuilder();
            for (byte b : d.digest()) s.append(String.format("%02x", b & 255));
            return s.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }
}
