package org.csrecomp.crimsonskies;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.res.ColorStateList;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.Map;

/**
 * What the app's icon opens. The APK holds no game code: it is made here, on the phone, from the player's own disc image
 * (libcsbuild.so: recompile, compile, link, a few minutes), once and again after an app update. When that is done
 * already, it offers Play and the cheat switches.
 */
public class SetupActivity extends Activity {
    private static final int PICK = 1;
    private static final int PICK_DLC = 2;
    private static final long UNPACK_BYTES = 300L << 20;  // the build step checks for its own room
    private static final long DLC_BYTES = 512L << 20;  // the import takes no more (common/dlc.cpp)

    private enum State { WORKING, NEEDS_DISC, FAILED, READY }

    // the work outlives the screen (leaving and returning must not start it twice), so it reports here
    private static volatile State state;
    private static volatile String message = "";
    private static volatile int permille = -1;  // -1: no known length
    private static volatile boolean running;
    private static volatile boolean importing;
    private static volatile String imported = "";  // what the last import said

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView text;
    private ProgressBar bar;
    private Button choose, retry, play, licences;
    private View cheats, extras;
    private Button importDlc;
    private TextView importText;
    private boolean started;  // the game was launched from this screen
    private boolean visible;
    private boolean picking;  // the file picker is up: nothing starts until it answers

    private static native String nativeExtractXbe(int fd, String out);

    private static native String nativeImportDlc(String source, String dataFolder);

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setGravity(Gravity.CENTER);
        page.setPadding(96, 48, 96, 48);
        TextView title = new TextView(this);
        title.setText("Crimson Skies Recomp");
        title.setTextSize(26);
        title.setGravity(Gravity.CENTER);
        text = new TextView(this);
        text.setTextSize(17);
        text.setGravity(Gravity.CENTER);
        text.setPadding(0, 32, 0, 32);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        choose = new Button(this);
        choose.setOnClickListener(v -> pick());
        retry = new Button(this);
        retry.setText("Try again");
        retry.setOnClickListener(v -> start());
        play = new Button(this);
        play.setText("Play");
        play.setTextSize(20);
        play.setOnClickListener(v -> play());
        play.setVisibility(View.GONE);  // until the game is ready
        cheats = cheatSwitches();
        extras = extrasBox();
        page.addView(title);
        page.addView(text);
        page.addView(bar, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        page.addView(choose);
        page.addView(retry);
        page.addView(play);
        page.addView(extras);
        page.addView(cheats);
        licences = new Button(this, null, android.R.attr.borderlessButtonStyle);
        licences.setText("Licences");
        licences.setOnClickListener(v -> showLicences());
        page.addView(licences);
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setFitsSystemWindows(true);
        scroll.addView(page);
        setContentView(scroll);
        picking = saved != null && saved.getBoolean("picking");
        // a finished or failed run of an earlier screen is checked again
        if (!running && !picking) start();
    }

    @Override
    protected void onSaveInstanceState(Bundle saved) {
        super.onSaveInstanceState(saved);
        saved.putBoolean("picking", picking);
    }

    @Override
    protected void onResume() {
        super.onResume();
        visible = true;
        ui.post(show);
    }

    @Override
    protected void onPause() {
        super.onPause();
        visible = false;
        ui.removeCallbacks(show);
    }

    private final Runnable show = new Runnable() {
        @Override
        public void run() {
            State s = state;
            text.setText(message);
            bar.setVisibility(s == State.WORKING ? View.VISIBLE : View.GONE);
            bar.setIndeterminate(permille < 0);
            if (permille >= 0) bar.setProgress(permille);
            choose.setVisibility(s == State.NEEDS_DISC || s == State.FAILED ? View.VISIBLE : View.GONE);
            choose.setText(s == State.FAILED ? "Choose another file" : "Choose disc image");
            retry.setVisibility(s == State.FAILED ? View.VISIBLE : View.GONE);
            boolean ready = s == State.READY;
            boolean appeared = ready && play.getVisibility() != View.VISIBLE;
            play.setVisibility(ready ? View.VISIBLE : View.GONE);
            if (appeared) {
                play.requestFocus();  // a controller's A starts
            }
            cheats.setVisibility(ready ? View.VISIBLE : View.GONE);
            extras.setVisibility(ready ? View.VISIBLE : View.GONE);
            play.setEnabled(!importing);  // the game must not read the files while they are written
            importDlc.setEnabled(!importing);
            importText.setText(importing ? "Importing the downloaded content..." : imported);
            importText.setVisibility(importing || !imported.isEmpty() ? View.VISIBLE : View.GONE);
            licences.setVisibility(s == State.WORKING ? View.GONE : View.VISIBLE);
            if (ready) {
                text.setText("Ready to play.");
                // a test run ("--es args ...") has nobody to press Play
                if (testArgs() != null && !importing) {  // else keep polling
                    play();
                    return;
                }
            }
            if (visible) ui.postDelayed(this, 250);
        }
    };

    private void play() {
        if (started || importing) return;  // the game must not read files that are being written
        started = true;
        Intent game = new Intent(this, CsActivity.class);
        game.putExtra("args", testArgs());
        startActivity(game);
        finish();
    }

    /** Test arguments ("am start --es args"): debug builds only, as any app can start this screen. */
    private String testArgs() {
        boolean debuggable = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        return debuggable ? getIntent().getStringExtra("args") : null;
    }

    private void showLicences() {
        String all;
        try (InputStream in = getAssets().open("licenses.txt")) {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buffer = new byte[1 << 14];
            for (int n = in.read(buffer); n >= 0; n = in.read(buffer)) bytes.write(buffer, 0, n);
            all = new String(bytes.toByteArray(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            all = "The licences could not be read.";
        }
        ListView list = new ListView(this);  // one line per row: the text is long
        list.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, all.split("\n")));
        list.setDivider(null);
        new AlertDialog.Builder(this).setTitle("Licences").setView(list).setPositiveButton("Close", null).show();
    }

    /** The downloaded planes: the import of the player's own copy, and the switch that puts them in the story. */
    private View extrasBox() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, 32, 0, 0);
        TextView heading = new TextView(this);
        heading.setText("Downloadable planes");
        heading.setTextSize(18);
        box.addView(heading);
        importDlc = new Button(this);
        importDlc.setText("Import downloaded content (.zip)");
        importDlc.setOnClickListener(v -> pickDlc());
        box.addView(importDlc);
        importText = new TextView(this);
        importText.setTextSize(15);
        box.addView(importText);
        Switch s = new Switch(this);
        s.setText("Campaign planes (fly the downloaded planes in the story)");
        s.setTextSize(16);
        s.setPadding(24, 20, 48, 20);
        tint(s);
        s.setChecked(Extras.campaignPlanes(this));
        s.setOnCheckedChangeListener((view, on) -> Extras.setCampaignPlanes(this, on));
        box.addView(s);
        return box;
    }

    /** The phone theme's own colours are near black on this page: on and off looked the same. */
    private static void tint(Switch s) {
        int[][] states = {{android.R.attr.state_checked}, {}};
        s.setThumbTintList(new ColorStateList(states, new int[] {0xFFFFB300, 0xFFBDBDBD}));
        s.setTrackTintList(new ColorStateList(states, new int[] {0xFFFFD54F, 0xFF9E9E9E}));
    }

    private void pickDlc() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, PICK_DLC);
    }

    /** A copy of the chosen zip goes to the import, which keeps what it needs in the game's data folder. */
    private void importDlc(Uri uri) {
        if (importing) return;
        importing = true;
        final Context app = getApplicationContext();
        new Thread(() -> {
            File copy = new File(app.getCacheDir(), "dlc-import.zip");
            try (InputStream in = app.getContentResolver().openInputStream(uri)) {
                long free = app.getCacheDir().getUsableSpace();
                if (free < UNPACK_BYTES) throw new IOException("Not enough free space: free about 1 GB, then try again.");
                copyAtMost(in, copy, DLC_BYTES);
                System.loadLibrary("csdisc");
                imported = nativeImportDlc(copy.getPath(), new File(app.getExternalFilesDir(null), "data").getPath());
            } catch (Throwable e) {
                Log.e("CrimsonSetup", "import", e);
                imported = "The import failed: " + (e.getMessage() != null ? e.getMessage() : e.toString());
            } finally {
                copy.delete();
                importing = false;
            }
        }).start();
    }

    private static void copyAtMost(InputStream in, File to, long most) throws IOException {
        if (in == null) throw new IOException("That file can't be opened.");
        try (OutputStream out = new FileOutputStream(to)) {
            byte[] buffer = new byte[1 << 16];
            long total = 0;
            for (int n = in.read(buffer); n >= 0; n = in.read(buffer)) {
                if ((total += n) > most) throw new IOException("That file is far larger than the DLC. Choose the DLC's own .zip.");
                out.write(buffer, 0, n);
            }
        }
    }

    /** Two columns of switches, kept between starts. */
    private View cheatSwitches() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, 32, 0, 0);
        TextView heading = new TextView(this);
        heading.setText("Cheats");
        heading.setTextSize(18);
        box.addView(heading);
        LinearLayout row = null;
        for (int i = 0; i < Cheats.KEYS.length; i++) {
            if (i % 2 == 0) {
                row = new LinearLayout(this);
                box.addView(row);
            }
            final String key = Cheats.KEYS[i];
            Switch s = new Switch(this);
            s.setText(Cheats.NAMES[i]);
            s.setTextSize(16);
            s.setPadding(24, 20, 48, 20);
            tint(s);
            s.setChecked(Cheats.on(this, key));
            s.setOnCheckedChangeListener((view, on) -> Cheats.set(this, key, on));
            row.addView(s, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        }
        return box;
    }

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        picking = true;
        startActivityForResult(i, PICK);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PICK_DLC) {
            if (result == RESULT_OK && data != null && data.getData() != null) importDlc(data.getData());
            if (state == null) start();  // the screen was recreated behind the picker
            return;
        }
        if (request != PICK) return;
        picking = false;
        if (result != RESULT_OK || data == null || data.getData() == null) {
            if (state == null) start();  // the screen was recreated behind the picker: show where things stand
            return;
        }
        Uri uri = data.getData();
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException e) {
            state = State.FAILED;
            message = "The app could not keep access to that file. Put it in the Download folder and choose it there.";
            return;
        }
        DiscSource.remember(this, uri);
        start();
    }

    private void start() {
        if (running) return;
        running = true;
        state = State.WORKING;
        message = "Checking your game files...";
        permille = -1;
        final Context app = getApplicationContext();
        new Thread(() -> {
            try {
                prepare(app);
            } catch (Throwable e) {
                Log.e("CrimsonSetup", "setup", e);
                state = State.FAILED;
                message = "Setup stopped: " + (e.getMessage() != null ? e.getMessage() : e.toString());
            } finally {
                running = false;
            }
        }).start();
    }

    private static void fail(String why) {
        state = State.FAILED;
        message = why;
    }

    private static void prepare(Context app) throws Exception {
        if (!DiscSource.chosen(app)) {
            state = State.NEEDS_DISC;
            message = "To play, this app needs your own copy of the game: a disc image (.iso) of the original Xbox "
                    + "Crimson Skies.\nCopy it to the phone, then choose it here.";
            return;
        }
        File own = app.getFilesDir();
        File setup = new File(own, "setup");
        File code = new File(own, "gamecode");
        File xbe = new File(setup, "default.xbe");
        if ((!setup.isDirectory() && !setup.mkdirs()) || (!code.isDirectory() && !code.mkdirs())) {
            fail("The phone's storage could not be written.");
            return;
        }
        System.loadLibrary("csdisc");
        ParcelFileDescriptor disc;
        try {
            disc = DiscSource.open(app);
        } catch (IOException e) {
            fail("Your disc image can't be opened. Was it moved or deleted?");
            return;
        }
        try (ParcelFileDescriptor held = disc) {
            String why = nativeExtractXbe(held.getFd(), xbe.getPath());
            if (why == null || !why.isEmpty()) {
                fail(why == null ? "The disc image could not be read." : why);
                return;
            }
        }

        // the build serves this app version and this game
        long installed;
        try {
            installed = app.getPackageManager().getPackageInfo(app.getPackageName(), 0).lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            throw new IOException(e);
        }
        String want = installed + " " + SetupLogic.sha1(xbe);
        File marker = new File(code, "built");
        File library = new File(code, "libgame.so");
        if (library.isFile() && marker.isFile()
                && want.equals(new String(Files.readAllBytes(marker.toPath()), StandardCharsets.UTF_8))) {
            SetupLogic.delete(setup);
            state = State.READY;
            return;
        }

        marker.delete();
        File work = new File(setup, "work");
        SetupLogic.delete(work);
        if (own.getUsableSpace() < UNPACK_BYTES) {
            fail("Not enough free space: free about 1 GB on the phone, then try again.");
            return;
        }
        message = "Unpacking the build tools...";
        File recipe = new File(work, "recipe");
        File tmp = new File(work, "tmp");
        if (!recipe.mkdirs() || !tmp.mkdirs()) {
            fail("The phone's storage could not be written.");
            return;
        }
        SetupLogic.unzip(app.getAssets().open("recipe.zip"), recipe);

        String libs = app.getApplicationInfo().nativeLibraryDir;
        ProcessBuilder p = new ProcessBuilder(libs + "/libcsbuild.so", "--game", xbe.getPath());
        Map<String, String> env = p.environment();
        env.put("CS_RECIPE_DIR", recipe.getPath());
        env.put("CS_CODE_DIR", code.getPath());
        env.put("ZIG_LIB_DIR", new File(recipe, "zig-lib").getPath());
        env.put("ZIG_GLOBAL_CACHE_DIR", new File(work, "cache").getPath());
        env.put("ZIG_LOCAL_CACHE_DIR", new File(work, "cache").getPath());
        env.put("HOME", work.getPath());
        env.put("TMPDIR", tmp.getPath());
        p.redirectErrorStream(true);

        // the player can send this: files/data/logs/setup.log. Logging never decides whether the build succeeds
        File logs = new File(app.getExternalFilesDir(null), "data/logs");
        logs.mkdirs();
        String failure = null;
        int exit;
        PrintWriter log = null;
        try {
            log = new PrintWriter(new File(logs, "setup.log"), "UTF-8");
        } catch (IOException e) {
            Log.w("CrimsonSetup", "no setup log", e);
        }
        Process build = p.start();
        try (BufferedReader out = new BufferedReader(
                new InputStreamReader(build.getInputStream(), StandardCharsets.UTF_8))) {
            for (String line = out.readLine(); line != null; line = out.readLine()) {
                if (log != null) {
                    log.println(line);
                    log.flush();
                }
                SetupLogic.Progress step = SetupLogic.parseProgress(line);
                if (step != null) {
                    message = step.text + "\nKeep this screen open.";
                    permille = (int) (step.value * 1000);
                }
                String reason = SetupLogic.parseFailure(line);
                if (reason != null) failure = reason;
            }
            exit = build.waitFor();
        } finally {
            build.destroy();
            if (log != null) log.close();
        }
        File buildLog = new File(code, "build.log");  // the compiler's own output
        if (buildLog.isFile()) {
            try {
                Files.copy(buildLog.toPath(), new File(logs, "build.log").toPath(), StandardCopyOption.REPLACE_EXISTING);
            } catch (IOException e) {
                Log.w("CrimsonSetup", "build.log not copied", e);
            }
        }
        if (exit != 0 || !library.isFile()) {
            fail(failure != null ? failure : "The game could not be prepared (code " + exit + ").");
            return;
        }
        Files.write(marker.toPath(), want.getBytes(StandardCharsets.UTF_8));
        SetupLogic.delete(setup);  // the unpacked tools and the compiler's cache: the APK still has them
        state = State.READY;
    }
}
