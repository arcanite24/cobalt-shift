package studio.deimos.cobaltshift;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.util.Log;
import android.util.TypedValue;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Console-style Android launcher & Disc 1 + Disc 2 unpacked Marketplace installer
 * for Cobalt Shift (Forza Motorsport 3 Ultimate Collection v0.0.0.8).
 *
 * When Disc 1 (game/disc/default.xex) is already present and the user tapped the
 * main app icon, launches CobaltShiftActivity immediately. When Disc 1 is missing
 * or opened via the "Setup Disc 1 & 2" shortcut, displays Disc 1 / Disc 2 mount
 * diagnostics, storage selection, and a folder importer.
 */
public class SetupActivity extends Activity implements View.OnClickListener {
    private static final String TAG = "CobaltShiftSetup";
    private static final String SETUP_ACTION = "studio.deimos.cobaltshift.SETUP";
    private static final int REQUEST_DISC1_FOLDER = 0x4351;
    private static final int REQUEST_DISC2_FOLDER = 0x4352;
    private static final int BG_COLOR = Color.rgb(10, 18, 32);
    private static final int CARD_COLOR = Color.rgb(18, 32, 56);
    private static final int ACCENT_COLOR = Color.rgb(74, 178, 255);
    private static final int OK_COLOR = Color.rgb(92, 224, 148);
    private static final int WARN_COLOR = Color.rgb(255, 196, 86);
    private static final int MUTED_COLOR = Color.rgb(156, 178, 206);

    private final List<File> volumes = new ArrayList<>();
    private File base;
    private RadioGroup storageGroup;
    private TextView disc1Status;
    private TextView disc2Status;
    private TextView presetStatus;
    private TextView pathHint;
    private TextView progressText;
    private ProgressBar progressBar;
    private Button playButton;
    private Button importDisc1Button;
    private Button importDisc2Button;
    private Button refreshButton;
    private volatile boolean busy;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        base = chooseBase();
        Intent intent = getIntent();
        boolean asked = intent != null && (SETUP_ACTION.equals(intent.getAction())
                || intent.getBooleanExtra("setup", false));
        if (isDisc1Ready() && !asked) {
            launchGame();
            return;
        }
        buildLayout();
        refreshStatus();
        getWindow().getDecorView().post(new Runnable() {
            @Override
            public void run() {
                applyFullscreen();
            }
        });
    }

    private File chooseBase() {
        volumes.clear();
        File[] folders = getExternalFilesDirs(null);
        if (folders != null) {
            for (File folder : folders) {
                if (folder != null) volumes.add(folder);
            }
        }
        if (volumes.isEmpty()) volumes.add(getFilesDir());
        for (File folder : volumes) {
            if (new File(folder, CobaltShiftActivity.DISC1_XEX).isFile()) return folder;
        }
        return volumes.get(0);
    }

    private boolean isDisc1Ready() {
        return new File(base, CobaltShiftActivity.DISC1_XEX).isFile();
    }

    private int countDisc2MarketplacePacks() {
        File dir = new File(base, CobaltShiftActivity.DISC2_MARKETPLACE);
        if (!dir.isDirectory()) return 0;
        File[] entries = dir.listFiles();
        if (entries == null) return 0;
        int count = 0;
        for (File entry : entries) {
            if (entry.isDirectory() && new File(entry, "Media").isDirectory()) {
                count++;
            }
        }
        return count;
    }

    private boolean hasDisc2Raw() {
        File dir = new File(base, CobaltShiftActivity.DISC2_RAW);
        if (!dir.isDirectory()) return false;
        String[] entries = dir.list();
        return entries != null && entries.length > 0;
    }

    private void launchGame() {
        Intent intent = new Intent(this, CobaltShiftActivity.class);
        startActivity(intent);
        finish();
    }

    @SuppressWarnings("deprecation")
    private void applyFullscreen() {
        if (getWindow() == null) return;
        getWindow().setStatusBarColor(Color.TRANSPARENT);
        getWindow().setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            getWindow().setAttributes(lp);
            WindowInsetsController ctrl = getWindow().getInsetsController();
            if (ctrl != null) {
                ctrl.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                ctrl.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
            }
        }
    }

    private int dp(int value) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics()));
    }

    private void buildLayout() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BG_COLOR);
        scroll.setFillViewport(true);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(28), dp(24), dp(28), dp(24));
        scroll.addView(root);

        TextView title = new TextView(this);
        title.setText("COBALT SHIFT — FORZA MOTORSPORT 3 (ANDROID)");
        title.setTextColor(ACCENT_COLOR);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        TextView subtitle = new TextView(this);
        subtitle.setText("Native ForzaTech Stage 4 | 1080p SGSR 2 (75%) @ 60 fps | Disc 1 + Disc 2 Marketplace");
        subtitle.setTextColor(MUTED_COLOR);
        subtitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        subtitle.setPadding(0, dp(4), 0, dp(16));
        root.addView(subtitle);

        LinearLayout statusCard = new LinearLayout(this);
        statusCard.setOrientation(LinearLayout.VERTICAL);
        statusCard.setBackgroundColor(CARD_COLOR);
        statusCard.setPadding(dp(16), dp(14), dp(16), dp(14));
        root.addView(statusCard);

        disc1Status = makeStatusLine(statusCard);
        disc2Status = makeStatusLine(statusCard);
        presetStatus = makeStatusLine(statusCard);
        pathHint = makeStatusLine(statusCard);
        pathHint.setTextColor(MUTED_COLOR);
        pathHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);

        if (volumes.size() > 1) {
            TextView volLabel = new TextView(this);
            volLabel.setText("STORAGE VOLUME");
            volLabel.setTextColor(ACCENT_COLOR);
            volLabel.setTypeface(Typeface.DEFAULT_BOLD);
            volLabel.setPadding(0, dp(16), 0, dp(6));
            root.addView(volLabel);

            storageGroup = new RadioGroup(this);
            storageGroup.setOrientation(LinearLayout.HORIZONTAL);
            for (int i = 0; i < volumes.size(); i++) {
                File vol = volumes.get(i);
                RadioButton rb = new RadioButton(this);
                rb.setId(i + 1);
                boolean removable = false;
                try {
                    removable = Environment.isExternalStorageRemovable(vol);
                } catch (IllegalArgumentException ignored) {
                }
                rb.setText(removable ? "SD Card" : "Internal Storage");
                rb.setTextColor(Color.WHITE);
                rb.setChecked(vol.equals(base));
                final File chosen = vol;
                rb.setOnClickListener(new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        base = chosen;
                        refreshStatus();
                    }
                });
                storageGroup.addView(rb);
            }
            root.addView(storageGroup);
        }

        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setPadding(0, dp(18), 0, dp(12));
        root.addView(actions);

        playButton = makeButton("Launch Cobalt Shift", actions);
        importDisc1Button = makeButton("Import Disc 1 Folder", actions);
        importDisc2Button = makeButton("Import Disc 2 Folder", actions);
        refreshButton = makeButton("Refresh", actions);

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setIndeterminate(true);
        progressBar.setVisibility(View.GONE);
        root.addView(progressBar);

        progressText = new TextView(this);
        progressText.setTextColor(MUTED_COLOR);
        progressText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        progressText.setPadding(0, dp(6), 0, 0);
        root.addView(progressText);

        setContentView(scroll);
        playButton.requestFocus();
    }

    private TextView makeStatusLine(LinearLayout parent) {
        TextView tv = new TextView(this);
        tv.setTextColor(Color.WHITE);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        tv.setPadding(0, dp(3), 0, dp(3));
        parent.addView(tv);
        return tv;
    }

    private Button makeButton(String label, LinearLayout parent) {
        Button btn = new Button(this);
        btn.setText(label);
        btn.setFocusable(true);
        btn.setOnClickListener(this);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(0, 0, dp(10), 0);
        parent.addView(btn, lp);
        return btn;
    }

    private void refreshStatus() {
        boolean d1 = isDisc1Ready();
        int packs = countDisc2MarketplacePacks();
        boolean d2Raw = hasDisc2Raw();

        disc1Status.setText("Disc 1 (required): " + (d1 ? "READY (default.xex found)" : "MISSING"));
        disc1Status.setTextColor(d1 ? OK_COLOR : WARN_COLOR);

        if (packs > 0) {
            disc2Status.setText(String.format(Locale.ROOT,
                    "Disc 2 (Marketplace): READY (%d unpacked pack(s))", packs));
            disc2Status.setTextColor(OK_COLOR);
        } else if (d2Raw) {
            disc2Status.setText("Disc 2 (raw STFS): DETECTED (will unpack on first launch)");
            disc2Status.setTextColor(OK_COLOR);
        } else {
            disc2Status.setText("Disc 2 (optional tracks/cars): NOT INSTALLED");
            disc2Status.setTextColor(MUTED_COLOR);
        }

        presetStatus.setText("Hardware Preset: Native Stage 4 | 1080p SGSR 2 (75%) | 60 fps | 300ms Debounce");
        presetStatus.setTextColor(ACCENT_COLOR);

        pathHint.setText("Game folder: " + new File(base, "game").getAbsolutePath()
                + "\nPush over USB: tools/cobalt_android.py push-data");

        playButton.setEnabled(d1 && !busy);
        importDisc1Button.setEnabled(!busy);
        importDisc2Button.setEnabled(!busy);
        refreshButton.setEnabled(!busy);
    }

    @Override
    public void onClick(View view) {
        if (busy) return;
        if (view == playButton) {
            launchGame();
        } else if (view == importDisc1Button) {
            openFolderPicker(REQUEST_DISC1_FOLDER);
        } else if (view == importDisc2Button) {
            openFolderPicker(REQUEST_DISC2_FOLDER);
        } else if (view == refreshButton) {
            refreshStatus();
        }
    }

    private void openFolderPicker(int requestCode) {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        startActivityForResult(intent, requestCode);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
        final Uri treeUri = data.getData();
        final File destination = requestCode == REQUEST_DISC2_FOLDER
                ? new File(base, CobaltShiftActivity.DISC2_MARKETPLACE)
                : new File(base, "game/disc");
        busy = true;
        progressBar.setVisibility(View.VISIBLE);
        progressText.setText("Copying files to " + destination.getAbsolutePath() + " ...");
        refreshStatus();
        new Thread(new Runnable() {
            @Override
            public void run() {
                int copied = 0;
                String err = null;
                try {
                    String rootDocId = DocumentsContract.getTreeDocumentId(treeUri);
                    copied = copyTreeRecursive(treeUri, rootDocId, destination);
                } catch (Exception ex) {
                    Log.e(TAG, "folder import failed", ex);
                    err = ex.getMessage();
                }
                final int total = copied;
                final String failure = err;
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        busy = false;
                        progressBar.setVisibility(View.GONE);
                        progressText.setText(failure == null
                                ? "Imported " + total + " file(s)."
                                : "Import error: " + failure);
                        refreshStatus();
                    }
                });
            }
        }).start();
    }

    private int copyTreeRecursive(Uri treeUri, String docId, File destDir) throws IOException {
        if (!destDir.isDirectory() && !destDir.mkdirs()) {
            throw new IOException("Cannot create " + destDir);
        }
        int count = 0;
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, docId);
        String[] proj = new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE
        };
        try (Cursor cursor = getContentResolver().query(childrenUri, proj, null, null, null)) {
            if (cursor == null) return 0;
            while (cursor.moveToNext()) {
                String childId = cursor.getString(0);
                String name = cursor.getString(1);
                String mime = cursor.getString(2);
                if (name == null || name.isEmpty() || name.contains("..")) continue;
                File out = new File(destDir, name);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    count += copyTreeRecursive(treeUri, childId, out);
                } else {
                    Uri fileUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, childId);
                    try (InputStream in = getContentResolver().openInputStream(fileUri);
                         OutputStream os = new FileOutputStream(out)) {
                        if (in != null) {
                            byte[] buf = new byte[65536];
                            for (int r; (r = in.read(buf)) > 0; ) {
                                os.write(buf, 0, r);
                            }
                            count++;
                        }
                    }
                }
            }
        }
        return count;
    }
}
