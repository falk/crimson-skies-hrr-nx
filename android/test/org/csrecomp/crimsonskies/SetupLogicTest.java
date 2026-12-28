package org.csrecomp.crimsonskies;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public class SetupLogicTest {
    static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    static byte[] zip(String... names) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream z = new ZipOutputStream(bytes)) {
            for (String n : names) {
                z.putNextEntry(new ZipEntry(n));
                z.write("abc".getBytes("UTF-8"));
                z.closeEntry();
            }
        }
        return bytes.toByteArray();
    }

    public static void main(String[] args) throws Exception {
        SetupLogic.Progress p = SetupLogic.parseProgress("progress 0.420 Compiling the game code (3 of 65)");
        check(p != null && p.value == 0.42 && p.text.equals("Compiling the game code (3 of 65)"), "progress");
        for (String bad : new String[] {"progress x y", "progress 1.5 y", "progress NaN y", "progress 0.5", "hello", ""})
            check(SetupLogic.parseProgress(bad) == null, "not progress: " + bad);
        check("No space".equals(SetupLogic.parseFailure("Setup stopped: No space")), "failure");
        check(SetupLogic.parseFailure("Crimson Skies first start failed: x") == null, "not the plain line");

        File dir = Files.createTempDirectory("setup").toFile();
        File into = new File(dir, "into");
        check(into.mkdirs(), "mkdir");
        SetupLogic.unzip(new ByteArrayInputStream(zip("a.txt", "b/c/d.txt")), into);
        check(new File(into, "b/c/d.txt").length() == 3, "unzip");
        for (String evil : new String[] {"../x", "b/../../x"}) {
            try {
                SetupLogic.unzip(new ByteArrayInputStream(zip(evil)), into);
                throw new AssertionError("escaped: " + evil);
            } catch (IOException expected) {
            }
        }
        check(!new File(dir, "x").exists(), "nothing outside");
        check("a9993e364706816aba3e25717850c26c9cd0d89d".equals(SetupLogic.sha1(new File(into, "a.txt"))), "sha1");
        SetupLogic.delete(dir);
        check(!dir.exists(), "delete");
        System.out.println("SetupLogic: all passed");
    }
}
