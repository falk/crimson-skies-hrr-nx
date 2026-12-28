package org.csrecomp.crimsonskies;

import java.nio.file.Files;
import java.nio.charset.StandardCharsets;
import android.content.pm.PackageManager;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.ViewGroup;
import android.view.WindowManager;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.libsdl.app.SDLActivity;

/** The game's activity: SDL's, loading libmain.so (SDL is linked into it). */
public class CsActivity extends SDLActivity {
    private TouchControlsView touch;
    private AlertDialog menu;

    /** The screen stays on while the game is up: with it off, Android freezes the app. */
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // no layout: the libraries did not load, and SDL shows its error
        if (mLayout != null) {
            touch = new TouchControlsView(this);
            mLayout.addView(touch, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }
    }

    /** A controller's Select (Back) opens the cheats, and does not reach the game. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (isSelect(e)) {
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) showCheats();
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    /** Select, not the phone's own back button or gesture. */
    private static boolean isSelect(KeyEvent e) {
        if (e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_SELECT) return true;
        return e.getKeyCode() == KeyEvent.KEYCODE_BACK
                && (e.getSource() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
    }

    /** Over the running game (it does not pause). A switch works at once and is kept for the next start. */
    void showCheats() {
        if (menu != null && menu.isShowing()) return;
        boolean[] on = new boolean[Cheats.KEYS.length];
        for (int i = 0; i < on.length; i++) on[i] = Cheats.on(this, Cheats.KEYS[i]);
        if (touch != null) touch.release();
        menu = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Cheats")
                .setMultiChoiceItems(Cheats.NAMES, on, (d, which, checked) -> {
                    Cheats.set(this, Cheats.KEYS[which], checked);
                    nativeSetOption(Cheats.KEYS[which], checked);
                })
                .setPositiveButton("Resume", null)
                .create();
        // Select closes it again (the B button does too)
        final boolean[] pressedHere = {false};  // the release of the press that opened the menu must not close it
        menu.setOnKeyListener((d, code, e) -> {
            if (!isSelect(e)) return false;
            if (e.getAction() == KeyEvent.ACTION_DOWN) {
                if (e.getRepeatCount() == 0) pressedHere[0] = true;
            } else if (e.getAction() == KeyEvent.ACTION_UP) {
                if (pressedHere[0] && !e.isCanceled()) d.dismiss();
                pressedHere[0] = false;
            }
            return true;
        });
        menu.show();
    }

    @Override
    protected void onDestroy() {
        if (menu != null) menu.dismiss();
        super.onDestroy();
    }

    static native void nativeSetOption(String key, boolean on);

    /** A finger lifted while another window was on top never reports: let go of everything. */
    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused && touch != null) touch.release();
    }

    // the on-screen controls' state and whether a controller is connected (runtime/linux/input_linux.cpp)
    static native void nativeTouchPad(int buttons, int analog, int lx, int ly, int rx, int ry);
    static native boolean nativeHasGamepad();

    /** Called by the native code where the game restarts itself (kernel/boot.cpp, Relaunch). */
    public void restartGame() {
        Intent i = new Intent(this, RestartActivity.class);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        i.putExtra("pid", Process.myPid());
        i.putExtra("args", getIntent().getStringExtra("args"));
        startActivity(i);
    }

    /**
     * The game's own code first: it is not in the APK (SetupActivity made it from the player's disc), and it pulls in
     * libmain.so, which cannot load without it.
     */
    @Override
    public void loadLibraries() {
        // Android can bring this screen back without the start screen: a build from before an app update must not load
        String built = "";
        long installed = -1;
        try {
            built = new String(Files.readAllBytes(new File(getFilesDir(), "gamecode/built").toPath()), StandardCharsets.UTF_8);
            installed = getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime;
        } catch (IOException | PackageManager.NameNotFoundException e) {
            // handled below
        }
        if (!built.startsWith(installed + " ")) {
            throw new RuntimeException("Open Crimson Skies from its icon: the game must be prepared again.");
        }
        System.load(new File(getFilesDir(), "gamecode/libgame.so").getPath());
        super.loadLibraries();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};
    }

    /**
     * The disc image SetupActivity found, as a descriptor held open for the game; "am start -n .../.SetupActivity --es
     * args '...'" replaces the other arguments for tests.
     */
    @Override
    protected String[] getArguments() {
        String iso = getExternalFilesDir(null) + "/game.iso";
        try {
            ParcelFileDescriptor disc = DiscSource.open(this);
            if (disc != null) iso = "/proc/self/fd/" + disc.detachFd();
        } catch (IOException e) {
            // never another disc than the one the game's code was made from: the game says it has none
            iso = "/disc-not-readable.iso";
            Log.e("CrimsonSkies", "the disc image cannot be opened", e);
        }
        String args = getIntent().getStringExtra("args");
        List<String> all = new ArrayList<>();
        all.add(iso);
        Cheats.addArguments(this, all);  // first: a test's own --option comes later and wins
        Extras.addArguments(this, all);
        all.addAll(Arrays.asList((args == null ? "--renderer vulkan" : args.trim()).split(" +")));
        return all.toArray(new String[0]);
    }
}
