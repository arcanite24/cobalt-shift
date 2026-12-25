package studio.deimos.cobaltshift;

import android.content.Intent;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLControllerManager;

/**
 * SDL activity for Cobalt Shift (Forza Motorsport 3 Ultimate Collection on Android).
 *
 * Layout under the first app external files directory containing game/disc/default.xex:
 *   game/disc/default.xex                                      (Disc 1)
 *   game/content/0000000000000000/4D53084D/00000002/           (Disc 2 unpacked Marketplace packs)
 *   game/disc2-raw/                                            (Disc 2 raw STFS fallback)
 *   user/                                                      (saves, settings, caches, logs)
 *
 * Tooling overrides:
 *   adb shell am start -n studio.deimos.cobaltshift/.CobaltShiftActivity \
 *       --es env.NAME VALUE \
 *       --esa args --cobalt_native_renderer=native,--cobalt_native_renderer_quality=1
 */
public class CobaltShiftActivity extends SDLActivity {
    private static final String TAG = "CobaltShift";
    static final String ARGUMENTS_FILE = "user/config/android-arguments.txt";
    static final String DISC1_XEX = "game/disc/default.xex";
    static final String DISC2_MARKETPLACE = "game/content/0000000000000000/4D53084D/00000002";
    static final String DISC2_RAW = "game/disc2-raw";

    private File base;
    private File driversDir;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        base = gameBase();
        setDefaultEnvironment("HOME", getFilesDir().getAbsolutePath());
        driversDir = new File(base, "user/drivers");
        setDefaultEnvironment("REX_ANDROID_DRIVERS_DIR", driversDir.getAbsolutePath());
        installBundledDrivers();

        String adreno = adrenoModel();
        if (adreno != null) {
            setDefaultEnvironment("COBALT_SHIFT_ADRENO_MODEL", adreno);
            String recommended = recommendedDriver(adreno);
            if (recommended != null) {
                setDefaultEnvironment("REX_ANDROID_RECOMMENDED_DRIVER", recommended);
            }
        }

        // Package build provenance for logs and crash diagnostics.
        File manifest = new File(getFilesDir(), "cobalt_shift_build.json");
        try (InputStream in = getAssets().open("cobalt_shift_build.json");
             OutputStream out = new FileOutputStream(manifest)) {
            copy(in, out);
            setEnvironment("COBALT_SHIFT_BUILD_MANIFEST", manifest.getAbsolutePath());
        } catch (IOException error) {
            Log.w(TAG, "no build manifest in package", error);
        }

        Intent intent = getIntent();
        Bundle extras = intent != null ? intent.getExtras() : null;
        if (extras != null) {
            for (String key : extras.keySet()) {
                if (key.startsWith("env.")) {
                    Object value = extras.get(key);
                    if (value != null) {
                        setEnvironment(key.substring(4), value.toString());
                    }
                }
            }
        }

        recordDisplayEnvironment();
        super.onCreate(savedInstanceState);

        // Override SDLActivity.onCreate()'s setWindowStyle(false) so Android never
        // draws status/navigation scrims or crops the 16:9 presentation.
        SDLActivity.setWindowStyle(true);
        applyImmersiveFullscreen();
        getWindow().getDecorView().post(new Runnable() {
            @Override
            public void run() {
                applyImmersiveFullscreen();
            }
        });
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        if (intent != null && intent.getBooleanExtra("show_when_locked", false)) {
            setShowWhenLocked(true);
            setTurnScreenOn(true);
        }

        if (!new File(base, DISC1_XEX).isFile()) {
            Toast.makeText(this,
                    "Cobalt Shift: Disc 1 missing. Open Setup to copy game/disc/default.xex into "
                            + new File(base, "game").getAbsolutePath(),
                    Toast.LENGTH_LONG).show();
        }
    }

    private File gameBase() {
        File[] folders = getExternalFilesDirs(null);
        File first = null;
        if (folders != null) {
            for (File folder : folders) {
                if (folder == null) continue;
                if (first == null) first = folder;
                if (new File(folder, DISC1_XEX).isFile()) return folder;
            }
        }
        return first != null ? first : getFilesDir();
    }

    @Override
    protected void onResume() {
        super.onResume();
        SDLActivity.setWindowStyle(true);
        applyImmersiveFullscreen();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveFullscreen();
            if (mSurface != null) {
                mSurface.requestFocus();
            }
        }
    }

    @SuppressWarnings("deprecation")
    private void applyImmersiveFullscreen() {
        if (getWindow() == null) return;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().setStatusBarColor(Color.TRANSPARENT);
        getWindow().setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            getWindow().setAttributes(lp);
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    // Clamp joystick motion directly through SDLControllerManager so Android
    // handheld sticks never double-deliver or clip analog axes.
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_CLASS_JOYSTICK) != 0
                && event.getActionMasked() == MotionEvent.ACTION_MOVE) {
            if (SDLControllerManager.handleJoystickMotionEvent(event)) {
                return true;
            }
        }
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"c++_shared", "rexruntime", "main"};
    }

    @Override
    public void loadLibraries() {
        if (!cpuHasFeatures("atomics", "asimdrdm")) {
            throw new UnsatisfiedLinkError("Cobalt Shift requires an ARMv8.2-A CPU "
                    + "(Cortex-A55, Cortex-A75 or newer).");
        }
        super.loadLibraries();
    }

    private static boolean cpuHasFeatures(String... features) {
        try (BufferedReader reader = new BufferedReader(new FileReader("/proc/cpuinfo"))) {
            for (String line; (line = reader.readLine()) != null; ) {
                if (!line.startsWith("Features")) continue;
                List<String> listed = java.util.Arrays.asList(
                        line.substring(line.indexOf(':') + 1).trim().split("\\s+"));
                for (String feature : features) {
                    if (!listed.contains(feature)) return false;
                }
                return true;
            }
        } catch (IOException ignored) {
            // Unreadable: continue loading.
        }
        return true;
    }

    @Override
    protected String[] getArguments() {
        List<String> arguments = new ArrayList<>();
        File disc1 = new File(base, "game/disc");
        File user = new File(base, "user");
        arguments.add("--game_data_root=" + disc1.getAbsolutePath());
        arguments.add("--user_data_root=" + user.getAbsolutePath());
        arguments.add("--log_file=" + new File(user, "logs/runtime.log").getAbsolutePath());

        // Disc 2 mount detection: unpacked Marketplace packs first, then raw STFS fallback.
        File contentRoot = new File(base, "game/content");
        File disc2Marketplace = new File(base, DISC2_MARKETPLACE);
        File disc2Raw = new File(base, DISC2_RAW);
        if (disc2Marketplace.isDirectory()) {
            arguments.add("--cobalt_content_root=" + contentRoot.getAbsolutePath());
            Log.i(TAG, "Disc 2 unpacked Marketplace detected: " + disc2Marketplace);
        }
        if (disc2Raw.isDirectory()) {
            arguments.add("--cobalt_disc2_root=" + disc2Raw.getAbsolutePath());
            Log.i(TAG, "Disc 2 raw directory detected: " + disc2Raw);
        }

        // Core ShiftGlue + Native ForzaTech Android 60 fps hardware defaults
        // (1080p SGSR 2 @ 75% render scale, Stage 4 native HUD, Medium quality preset).
        arguments.add("--gpu_backend=vulkan");
        arguments.add("--gpu_read_pointer_publish_dwords=1024");
        arguments.add("--cobalt_native_renderer=native");
        arguments.add("--cobalt_native_renderer_bypass_stage=4");
        arguments.add("--cobalt_native_renderer_quality=1");
        arguments.add("--cobalt_native_renderer_msaa=1");
        arguments.add("--cobalt_native_renderer_shadow_size=1024");
        arguments.add("--cobalt_native_renderer_shadow_cascades=2");
        arguments.add("--cobalt_native_anisotropy=4");
        arguments.add("--cobalt_native_target_width=1920");
        arguments.add("--cobalt_native_target_height=1080");
        arguments.add("--cobalt_native_render_scale_pct=75");
        arguments.add("--present_effect=sgsr2");
        arguments.add("--pinyon_shift_fh1_render_fps_limit=30");
        arguments.add("--cobalt_frontend_fps=60");
        arguments.add("--cobalt_native_fmv=true");

        File file = new File(base, ARGUMENTS_FILE);
        if (file.isFile()) {
            try (BufferedReader reader = new BufferedReader(new FileReader(file))) {
                for (String line; (line = reader.readLine()) != null; ) {
                    String trimmed = line.trim();
                    if (trimmed.startsWith("--")) arguments.add(trimmed);
                }
            } catch (IOException error) {
                Log.w(TAG, "launch arguments not read", error);
            }
        }
        Intent intent = getIntent();
        String[] given = intent != null ? intent.getStringArrayExtra("args") : null;
        if (given != null) Collections.addAll(arguments, given);
        return lastOfEach(arguments).toArray(new String[0]);
    }

    static List<String> lastOfEach(List<String> arguments) {
        LinkedHashMap<String, String> byName = new LinkedHashMap<>();
        List<String> others = new ArrayList<>();
        for (String argument : arguments) {
            int equals = argument.indexOf('=');
            if (!argument.startsWith("--") || equals < 0) {
                others.add(argument);
                continue;
            }
            String name = argument.substring(0, equals);
            byName.remove(name);
            byName.put(name, argument);
        }
        List<String> result = new ArrayList<>(byName.values());
        result.addAll(others);
        return result;
    }

    private void recordDisplayEnvironment() {
        Display display = getDisplay();
        if (display == null) return;
        Display.Mode mode = display.getMode();
        setEnvironment("REX_ANDROID_DISPLAY_DIAGNOSTICS", String.format(Locale.ROOT,
                "%s / Android %s; display=%d mode=%d %dx%d@%.2f rotation=%d; "
                        + "brightness=%d brightness_mode=%d window_brightness=%.3f color_mode=%d",
                Build.MODEL, Build.VERSION.RELEASE, display.getDisplayId(), mode.getModeId(),
                mode.getPhysicalWidth(), mode.getPhysicalHeight(), mode.getRefreshRate(),
                display.getRotation(),
                Settings.System.getInt(getContentResolver(), Settings.System.SCREEN_BRIGHTNESS, -1),
                Settings.System.getInt(getContentResolver(), Settings.System.SCREEN_BRIGHTNESS_MODE, -1),
                getWindow().getAttributes().screenBrightness, getWindow().getColorMode()));
    }

    private static String adrenoModel() {
        try (BufferedReader reader = new BufferedReader(
                new FileReader("/sys/class/kgsl/kgsl-3d0/gpu_model"))) {
            String line = reader.readLine();
            Matcher match = line != null ? Pattern.compile("Adreno(\\d{3})").matcher(line) : null;
            if (match != null && match.find()) {
                return match.group(1);
            }
        } catch (IOException ignored) {
            // Fall through to SOC_MODEL lookup.
        }
        if (Build.VERSION.SDK_INT >= 31) {
            switch (Build.SOC_MODEL) {
                case "SM8450": case "SM8475": return "730";
                case "SM8550": case "QCS8550": return "740";
                case "SM8635": return "735";
                case "SM8650": return "750";
                case "SM7475": return "725";
                case "SM7550": return "720";
                case "SM7675": return "732";
                case "SM8750": return "830";
                default: break;
            }
        }
        return null;
    }

    private static String recommendedDriver(String adreno) {
        return adreno.startsWith("7") || adreno.startsWith("8") ? "turnip-gen8-v37" : null;
    }

    private void installBundledDrivers() {
        try {
            String[] names = getAssets().list("drivers");
            if (names == null) return;
            for (String name : names) {
                String[] files = getAssets().list("drivers/" + name);
                if (files == null || files.length == 0) continue;
                File folder = new File(driversDir, name);
                folder.mkdirs();
                for (String file : files) {
                    File target = new File(folder, file);
                    long size = 0;
                    try (InputStream in = getAssets().open("drivers/" + name + "/" + file)) {
                        byte[] buffer = new byte[65536];
                        for (int read; (read = in.read(buffer)) > 0; ) size += read;
                    }
                    if (target.length() == size) continue;
                    try (InputStream in = getAssets().open("drivers/" + name + "/" + file);
                         OutputStream out = new FileOutputStream(target)) {
                        copy(in, out);
                    }
                    Log.i(TAG, "bundled GPU driver " + name + ": " + file + " installed");
                }
            }
        } catch (IOException error) {
            Log.w(TAG, "bundled GPU drivers not installed", error);
        }
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buffer = new byte[65536];
        for (int read; (read = in.read(buffer)) > 0; ) {
            out.write(buffer, 0, read);
        }
    }

    private static void setDefaultEnvironment(String name, String value) {
        if (Os.getenv(name) == null) {
            setEnvironment(name, value);
        }
    }

    private static void setEnvironment(String name, String value) {
        try {
            Os.setenv(name, value, true);
        } catch (ErrnoException error) {
            Log.e(TAG, "setenv " + name + " failed", error);
        }
    }
}
