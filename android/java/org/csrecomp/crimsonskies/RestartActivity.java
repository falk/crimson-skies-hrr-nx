package org.csrecomp.crimsonskies;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;

/** In a process of its own: ends the game's process and starts it again, as a fresh start needs a fresh process. */
public class RestartActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        int pid = getIntent().getIntExtra("pid", 0);
        if (pid > 0) Process.killProcess(pid);
        Intent game = new Intent(this, CsActivity.class);
        game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        game.putExtra("args", getIntent().getStringExtra("args"));
        startActivity(game);
        finish();
        Process.killProcess(Process.myPid());
    }
}
