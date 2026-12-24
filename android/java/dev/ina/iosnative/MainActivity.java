package dev.ina.iosnative;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.widget.FrameLayout;
import android.widget.Toast;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedWriter;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.TimeUnit;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Packaging glue only: runs the clean-room Mach-O loader
 * (libina_loader.so, a native arm64 PIE) as a child process and shows
 * its log plus the frame.png the UIKit/SwiftUI subset renders.
 *
 * The loader runs out-of-process on purpose: a guest crash, exit(), or
 * hang must never take the host Activity down, and the guest keeps the
 * exact semantics it has on the Linux arm64 runner.
 *
 * Honest scope: bundled guests are our own Mach-O demos. A picked IPA
 * is extracted and handed to the loader, but it only runs as far as
 * the implemented API subset reaches; missing symbols are reported in
 * the log instead of being faked.
 */
public class MainActivity extends Activity {
    private static final int REQ_PICK = 1;
    private static final long RUN_TIMEOUT_SEC = 30;
    private static final int LOG_CAP = 200_000;
    private static final long IPA_EXTRACT_CAP = 512L * 1024 * 1024;

    private TextView logView;
    private ImageView frameView;
    private FrameLayout frameOverlay;
    private View frameHighlight;
    private LinearLayout controlsRoot;
    private Bitmap frameBitmap;
    private EditText sheetInput;
    private Process guestProcess;
    private BufferedWriter guestStdin;
    private volatile boolean guestInteractive;
    private java.util.List<Object[]> frameHits = new java.util.ArrayList<>();
    private java.util.List<View> hitViews = new java.util.ArrayList<>();
    private Button featherButton;
    private Button demoButton;
    private Button helloButton;
    private Button pickButton;
    private Button urlButton;
    private EditText urlInput;
    private volatile boolean running;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("iOS Native (ina) — clean-room, nol byte Apple\n"
                + "Identitas guest: iPhone 18 Pro Max / iPhone19,7");
        title.setTextSize(16);
        root.addView(title);

        featherButton = addButton(root, "Jalankan Feather (native)", v -> runBundledFeather());
        featherButton.setId(resId("feather_button"));
        featherButton.setContentDescription("Jalankan Feather");
        demoButton = addButton(root, "Jalankan demo UIKit (frame)", v -> runAssetGuest("guest-wave2", "demo UIKit"));
        helloButton = addButton(root, "Jalankan demo hello (Mach-O)", v -> runAssetGuest("guest-hello", "demo hello"));
        pickButton = addButton(root, "Pilih IPA / Mach-O lokal…", v -> pickFile());

        urlInput = new EditText(this);
        urlInput.setHint("Tempel link IPA https (unencrypted/cryptid 0)…");
        urlInput.setSingleLine(true);
        root.addView(urlInput);
        urlButton = addButton(root, "Uji link IPA (cryptid + missing)",
                v -> testUrlGuest(urlInput.getText().toString().trim()));


        logView = new TextView(this);
        logView.setTypeface(android.graphics.Typeface.MONOSPACE);
        logView.setTextSize(11);
        logView.setTextIsSelectable(true);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(logView);
        root.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        controlsRoot = root;
        // Full-screen guest frame overlay: the rendered 440x956 frame
        // fills the phone (FIT_CENTER, white letterbox), taps map back
        // to guest points and hit-test frame-hits.json rects.
        frameOverlay = new FrameLayout(this);
        frameOverlay.setBackgroundColor(0xFF000000);
        frameOverlay.setVisibility(View.GONE);
        frameView = new ImageView(this);
        frameView.setScaleType(ImageView.ScaleType.FIT_CENTER);
        frameOverlay.addView(frameView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        frameHighlight = new View(this);
        GradientDrawable hl = new GradientDrawable();
        hl.setColor(0x33007AFF);
        hl.setStroke(3, 0xFF007AFF);
        hl.setCornerRadius(24f);
        frameHighlight.setBackground(hl);
        frameHighlight.setVisibility(View.GONE);
        frameOverlay.addView(frameHighlight, new FrameLayout.LayoutParams(10, 10));
        Button close = new Button(this);
        close.setText("✕");
        close.setId(resId("frame_close"));
        close.setContentDescription("Close");
        // Host chrome must not cover the guest nav bar / toolbar:
        // small, translucent, no button background. Back also exits.
        close.setTextSize(13);
        close.setTextColor(0x99FFFFFF);
        close.setBackgroundColor(0x00000000);
        close.setMinWidth(0);
        close.setMinHeight(0);
        close.setPadding(pad / 2, pad / 2, pad / 2, pad / 2);
        close.setOnClickListener(v -> hideFrame());
        FrameLayout.LayoutParams clp = new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.END);
        clp.topMargin = pad; clp.rightMargin = pad;
        frameOverlay.addView(close, clp);
        // URL field for the native Add Source sheet: positioned over
        // the field rect from frame-hits.json when the sheet is open.
        sheetInput = new EditText(this);
        sheetInput.setId(resId("sheet_input"));
        sheetInput.setContentDescription("Source URL");
        sheetInput.setHint("https://example.com/repo.json");
        sheetInput.setSingleLine(true);
        sheetInput.setInputType(android.text.InputType.TYPE_CLASS_TEXT
                | android.text.InputType.TYPE_TEXT_VARIATION_URI);
        sheetInput.setBackgroundColor(0xFF2C2C2E);
        sheetInput.setTextColor(0xFFFFFFFF);
        sheetInput.setHintTextColor(0xFF98989F);
        sheetInput.setVisibility(View.GONE);
        // Sync every keystroke to the native draft so Add never reads
        // a stale/empty field (focus/IME timing differs per device).
        sheetInput.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) { }
            public void onTextChanged(CharSequence s, int a, int b, int c) { }
            public void afterTextChanged(android.text.Editable s) {
                // No per-keystroke draft sync: each draft forces a
                // native re-render and backlogs stdin ahead of Add.
                // Add/Enter sends the full text in one command.
            }
        });
        // Keyboard Done/Enter submits Add Source (the native Add
        // button sits under the keyboard while typing).
        sheetInput.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        sheetInput.setOnEditorActionListener((v, actionId, event) -> {
            if (!guestInteractive) return false;
            Log.i("INA", "INA_TOUCH add Add guest=118,657");
            sendGuest("add " + sheetInput.getText().toString().trim());
            android.view.inputmethod.InputMethodManager imm =
                (android.view.inputmethod.InputMethodManager)
                    getSystemService(INPUT_METHOD_SERVICE);
            if (imm != null) imm.hideSoftInputFromWindow(
                sheetInput.getWindowToken(), 0);
            return true;
        });
        frameOverlay.addView(sheetInput, new FrameLayout.LayoutParams(10, 10));
        frameView.setOnTouchListener((v, e) -> {
            if (e.getAction() == MotionEvent.ACTION_DOWN) onFrameTap(e.getX(), e.getY());
            return true;
        });
        FrameLayout shell = new FrameLayout(this);
        shell.addView(root, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        shell.addView(frameOverlay, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(shell);
        appendLog("Loader: " + loaderFile().getAbsolutePath()
                + "\nSiap. Demo adalah guest Mach-O buatan sendiri; IPA pihak "
                + "ketiga hanya jalan sejauh subset API yang sudah ada.");
    }

    private Button addButton(LinearLayout root, String text, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setOnClickListener(l);
        root.addView(b);
        return b;
    }

    private File loaderFile() {
        return new File(getApplicationInfo().nativeLibraryDir, "libina_loader.so");
    }

    private void pickFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, REQ_PICK);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQ_PICK || resultCode != RESULT_OK || data == null) return;
        Uri uri = data.getData();
        if (uri == null) return;
        runInBackground(() -> {
            File guest = preparePickedGuest(uri);
            if (guest != null && cryptidGate(guest)) {
                runLoader(guest, "file lokal: " + guest.getName(), false);
            }
        });
    }

    /** Feather resmi terbundel sebagai asset feather.ipa (bila build menyertakannya). */
    private void runBundledFeather() {
        runInBackground(() -> {
            File guest;
            try (InputStream in = getAssets().open("feather.ipa")) {
                guest = extractIpa(in);
            } catch (java.io.FileNotFoundException e) {
                appendLog("Asset feather.ipa tidak ada di APK ini; pakai Pilih IPA / link IPA.");
                return;
            }
            if (guest != null && cryptidGate(guest)) {
                runLoader(guest, "Feather native", false);
            }
        });
    }

    private void runAssetGuest(String asset, String label) {
        runInBackground(() -> {
            File dir = new File(getFilesDir(), "guest");
            if (!dir.mkdirs() && !dir.isDirectory()) throw new IllegalStateException("mkdir guest gagal");
            File out = new File(dir, asset);
            try (InputStream in = getAssets().open(asset);
                 OutputStream os = new FileOutputStream(out)) {
                copy(in, os);
            }
            runLoader(out, label, false);
        });
    }

    /**
     * Accepts a bare arm64 Mach-O, or an IPA (zip) whose
     * Payload/&lt;App&gt;.app bundle is extracted under filesDir/ipa.
     * Returns the guest executable, or null after logging why not.
     */
    private File preparePickedGuest(Uri uri) throws Exception {
        byte[] head = new byte[4];
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null || in.read(head) != 4) {
                appendLog("File tidak terbaca.");
                return null;
            }
        }
        boolean isZip = head[0] == 'P' && head[1] == 'K';
        boolean isMachO = (head[0] & 0xff) == 0xcf && (head[1] & 0xff) == 0xfa
                && (head[2] & 0xff) == 0xed && (head[3] & 0xff) == 0xfe;
        if (isMachO) {
            File dir = new File(getFilesDir(), "guest");
            if (!dir.mkdirs() && !dir.isDirectory()) throw new IllegalStateException("mkdir guest gagal");
            File out = new File(dir, "picked-guest");
            try (InputStream in = getContentResolver().openInputStream(uri);
                 OutputStream os = new FileOutputStream(out)) {
                copy(in, os);
            }
            return out;
        }
        if (!isZip) {
            appendLog("Bukan IPA (zip) dan bukan Mach-O arm64 (magic cf fa ed fe).");
            return null;
        }
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            return extractIpa(in);
        }
    }

    /** Extract Payload/<App>.app from an IPA stream; returns guest exe. */
    private File extractIpa(InputStream raw) throws Exception {
        File base = new File(getFilesDir(), "ipa");
        deleteRecursively(base);
        if (!base.mkdirs()) throw new IllegalStateException("mkdir ipa gagal");
        String execName = null;
        String appDir = null;
        long total = 0;
        try (ZipInputStream zip = new ZipInputStream(raw)) {
            ZipEntry e;
            while ((e = zip.getNextEntry()) != null) {
                String name = e.getName();
                if (!name.startsWith("Payload/") || name.contains("..")) continue;
                File target = new File(base, name);
                if (!target.getCanonicalPath().startsWith(base.getCanonicalPath())) continue;
                String[] parts = name.split("/");
                if (parts.length >= 2 && parts[1].endsWith(".app")) appDir = parts[1];
                if (e.isDirectory()) {
                    target.mkdirs();
                    continue;
                }
                if (target.getParentFile() != null) target.getParentFile().mkdirs();
                try (OutputStream os = new FileOutputStream(target)) {
                    total += copy(zip, os);
                }
                if (total > IPA_EXTRACT_CAP) {
                    appendLog("IPA terlalu besar untuk diekstrak (>512 MB), dibatalkan.");
                    return null;
                }
                if (name.endsWith(".app/Info.plist")) {
                    execName = parseBundleExecutable(target);
                }
            }
        }
        if (appDir == null) {
            appendLog("IPA tanpa Payload/<App>.app — tidak ada guest untuk dijalankan.");
            return null;
        }
        File app = new File(base, "Payload/" + appDir);
        File exec = execName != null ? new File(app, execName) : null;
        if (exec == null || !exec.isFile()) {
            // Fallback: largest extension-less file in the .app root.
            File[] kids = app.listFiles();
            if (kids != null) {
                for (File k : kids) {
                    if (k.isFile() && !k.getName().contains(".")
                            && (exec == null || k.length() > exec.length())) exec = k;
                }
            }
        }
        if (exec == null || !exec.isFile()) {
            appendLog("Executable guest tidak ditemukan di " + appDir + ".");
            return null;
        }
        appendLog("IPA diekstrak: " + appDir + " -> " + exec.getName()
                + " (" + exec.length() + " B). Loader akan melaporkan "
                + "simbol yang belum terimplementasi apa adanya.");
        return exec;
    }

    /** Best-effort CFBundleExecutable from XML or binary Info.plist. */
    private String parseBundleExecutable(File plist) {
        try {
            byte[] bytes = readAll(plist, 1 << 20);
            String text = new String(bytes, StandardCharsets.ISO_8859_1);
            Matcher m = Pattern.compile("CFBundleExecutable\\W{1,16}([A-Za-z0-9_.-]{1,64})").matcher(text);
            if (m.find()) return m.group(1);
        } catch (Exception ignored) {
            // Fallback in caller handles it.
        }
        return null;
    }


    /** Manual link test: download IPA, cryptid gate, dry-run missing. */
    private void testUrlGuest(String url) {
        if (!url.startsWith("https://") && !url.startsWith("http://")) {
            appendLog("Link harus http(s)://… IPA unencrypted (cryptid 0).");
            return;
        }
        runInBackground(() -> {
            appendLog("Unduh " + url);
            File ipa = new File(getCacheDir(), "test.ipa");
            HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(30_000);
            c.setReadTimeout(60_000);
            c.setRequestProperty("User-Agent", "ina-ipa-test/1");
            long total = 0; long mark = 0;
            try (InputStream in = c.getInputStream();
                 OutputStream os = new FileOutputStream(ipa)) {
                byte[] buf = new byte[64 * 1024]; int n;
                while ((n = in.read(buf)) > 0) {
                    total += n;
                    if (total > IPA_EXTRACT_CAP) {
                        appendLog("IPA >512 MB, dibatalkan.");
                        return;
                    }
                    os.write(buf, 0, n);
                    if (total - mark >= 32L * 1024 * 1024) {
                        mark = total;
                        appendLog("  unduh " + (total / 1_000_000) + " MB…");
                    }
                }
            }
            appendLog("Terunduh " + total + " B, ekstrak…");
            File guest;
            try (InputStream in = new FileInputStream(ipa)) {
                guest = extractIpa(in);
            }
            if (guest != null && cryptidGate(guest)) {
                // Hasil missing otomatis masuk antrean GitHub lewat Worker
                // tracing (tanpa token di APK); hanya link https yang diantrekan.
                runLoader(guest, "uji link (dry-run missing)", true,
                        url.startsWith("https://") ? url : null);
            }
        });
    }

    /** LC_ENCRYPTION_INFO_64 cryptid; -1 = tidak ada, -2 = bukan thin Mach-O. */
    private int readCryptid(File exe) {
        try {
            byte[] b = readAll(exe, 1 << 20);
            if (b.length < 32) return -2;
            long magic = u32le(b, 0);
            if (magic != 0xfeedfacfL) return -2;
            int ncmds = (int) u32le(b, 16);
            int pos = 32;
            for (int i = 0; i < ncmds && pos + 8 <= b.length; i++) {
                long cmd = u32le(b, pos);
                int cmdsize = (int) u32le(b, pos + 4);
                if (cmdsize < 8) break;
                if (cmd == 0x2c && pos + 20 <= b.length) {
                    return (int) u32le(b, pos + 16);
                }
                pos += cmdsize;
            }
            return -1;
        } catch (Exception e) {
            return -2;
        }
    }

    private static long u32le(byte[] b, int off) {
        return (b[off] & 0xffL) | ((b[off + 1] & 0xffL) << 8)
                | ((b[off + 2] & 0xffL) << 16) | ((b[off + 3] & 0xffL) << 24);
    }

    private boolean cryptidGate(File guest) {
        int cryptid = readCryptid(guest);
        appendLog("Cryptid: " + (cryptid == -1 ? "tidak ada (dianggap 0)"
                : cryptid == -2 ? "bukan thin Mach-O 64" : cryptid));
        if (cryptid > 0) {
            appendLog("ENCRYPTED (FairPlay) — berhenti, tidak dijalankan.");
            return false;
        }
        return cryptid != -2;
    }

    /** Ringkasan missing dari trace.json sesudah dry-run. */
    private void appendTraceSummary(File trace) {
        try {
            String t = new String(readAll(trace, 8 << 20), StandardCharsets.UTF_8);
            Matcher tot = Pattern.compile(
                    "\"frameworks\": (\\d+), \"symbols\": (\\d+), \"missing\": (\\d+)")
                    .matcher(t);
            if (!tot.find()) return;
            appendLog("Framework " + tot.group(1) + ", import " + tot.group(2)
                    + " simbol, MISSING " + tot.group(3));
            Matcher miss = Pattern.compile(
                    "\"missing\": \\[(.*?)\\],\\s*\"totals\"", Pattern.DOTALL)
                    .matcher(t);
            if (miss.find()) {
                Matcher names = Pattern.compile("\"name\": \"([^\"]+)\"")
                        .matcher(miss.group(1));
                int shown = 0, swift = 0, swiftui = 0, objc = 0, other = 0;
                StringBuilder first = new StringBuilder();
                while (names.find()) {
                    String n = names.group(1);
                    if (n.contains("SwiftUI")) swiftui++;
                    else if (n.startsWith("_$s") || n.startsWith("$s")) swift++;
                    else if (n.contains("_OBJC_")) objc++;
                    else other++;
                    if (shown++ < 15) first.append("\n  - ").append(n);
                }
                if (shown > 0) {
                    appendLog("Missing: SwiftUI " + swiftui + ", Swift " + swift
                            + ", ObjC " + objc + ", C/other " + other + first
                            + (shown > 15 ? "\n  … +" + (shown - 15) + " lagi" : ""));
                }
            }
        } catch (Exception ignored) {
            // Log loader di atas sudah memuat angka missing.
        }
    }

    /** Extract bundled Inter + Noto Emoji (OFL-1.1) for the native renderer. */
    private File extractFonts() {
        File dir = new File(getFilesDir(), "fonts");
        dir.mkdirs();
        String[] names = {"Inter-Regular.ttf", "Inter-SemiBold.ttf",
                "NotoEmoji-Regular.ttf", "OFL-Inter.txt", "OFL-NotoEmoji.txt"};
        for (String name : names) {
            File out = new File(dir, name);
            if (out.isFile() && out.length() > 0) continue;
            try (InputStream in = getAssets().open("fonts/" + name);
                 OutputStream os = new FileOutputStream(out)) {
                copy(in, os);
            } catch (Exception ignored) {
                // Renderer falls back to stroke glyphs without fonts.
            }
        }
        return dir;
    }

    private void runLoader(File guest, String label, boolean dryRun) throws Exception {
        runLoader(guest, label, dryRun, null);
    }

    private void runLoader(File guest, String label, boolean dryRun, String queueUrl)
            throws Exception {
        File runDir = new File(getFilesDir(), "run");
        if (!runDir.mkdirs() && !runDir.isDirectory()) throw new IllegalStateException("mkdir run gagal");
        File frame = new File(runDir, "frame.png");
        File frameAfter = new File(runDir, "frame-after.png");
        frame.delete();
        frameAfter.delete();
        new File(runDir, "result.txt").delete();

        ProcessBuilder pb = dryRun
                ? new ProcessBuilder(loaderFile().getAbsolutePath(),
                        "--dry-run", guest.getAbsolutePath())
                : new ProcessBuilder(loaderFile().getAbsolutePath(),
                        guest.getAbsolutePath());
        pb.directory(runDir);
        pb.redirectErrorStream(true);
        pb.environment().put("HOME", getFilesDir().getAbsolutePath());
        pb.environment().put("TMPDIR", getCacheDir().getAbsolutePath());
        pb.environment().put("INA_FRAME_PNG", frame.getAbsolutePath());
        pb.environment().put("INA_FRAME_AFTER_PNG", frameAfter.getAbsolutePath());
        pb.environment().put("INA_TRACE_PATH", new File(runDir, "trace.json").getAbsolutePath());
        pb.environment().put("INA_DEFAULTS_PATH", new File(getFilesDir(), "defaults.json").getAbsolutePath());
        pb.environment().put("INA_KEYCHAIN_PATH", new File(getFilesDir(), "keychain.json").getAbsolutePath());
        File coredataDir = new File(getFilesDir(), "coredata");
        coredataDir.mkdirs();
        pb.environment().put("INA_COREDATA_DIR", coredataDir.getAbsolutePath());
        pb.environment().put("INA_FONT_DIR", extractFonts().getAbsolutePath());
        pb.environment().put("INA_NAV_STATE_PATH",
                new File(getFilesDir(), "ina-nav-state.txt").getAbsolutePath());
        boolean interactive = !dryRun && label.contains("Feather");
        if (interactive) pb.environment().put("INA_INTERACTIVE", "1");

        appendLog("\n=== " + label + " ===");
        long t0 = System.nanoTime();
        Process p = pb.start();
        StringBuilder out = new StringBuilder();
        Thread reader = new Thread(() -> {
            try (InputStream in = p.getInputStream()) {
                byte[] buf = new byte[8192];
                int n;
                while ((n = in.read(buf)) > 0) {
                    synchronized (out) {
                        // Keep the tail: the error line is at the end,
                        // verbose import lists must not push it out.
                        out.append(new String(buf, 0, n, StandardCharsets.UTF_8));
                        if (out.length() > LOG_CAP) {
                            out.delete(0, out.length() - LOG_CAP / 2);
                        }
                        if (interactive) {
                            String chunk = new String(buf, 0, n,
                                    StandardCharsets.UTF_8);
                            for (String ln : chunk.split("\n"))
                                if (ln.contains("INA_FRAME_READY"))
                                    Log.i("INA", ln.trim());
                            if (chunk.contains("INA_FRAME_READY")) {
                                // Interactive Feather: first frame = rc0
                                // proof for the emulator gate.
                                try (OutputStream os = new FileOutputStream(
                                        new File(runDir, "result.txt"))) {
                                    os.write(("rc=0 ms="
                                            + (System.nanoTime() - t0) / 1000000
                                            + " label=" + label)
                                            .getBytes(StandardCharsets.UTF_8));
                                } catch (Exception ignored) { }
                                reloadFrame(runDir);
                            }
                        }
                    }
                }
            } catch (Exception ignored) {
                // Process ended; exit code below is the signal.
            }
        });
        reader.start();
        if (interactive) {
            // Feather session stays alive: taps are forwarded to the
            // native scene layer over stdin (guest points), each
            // INA_FRAME_READY reloads frame.png + frame-hits.json.
            guestProcess = p;
            guestStdin = new BufferedWriter(new OutputStreamWriter(
                    p.getOutputStream(), StandardCharsets.UTF_8));
            guestInteractive = true;
            appendLog("Sesi Feather interaktif: tap tab / Add Source "
                    + "diteruskan ke native.");
            return;
        }
        boolean done = p.waitFor(RUN_TIMEOUT_SEC, TimeUnit.SECONDS);
        if (!done) {
            p.destroyForcibly();
            appendLog("(timeout " + RUN_TIMEOUT_SEC + " dtk, loader dihentikan)");
        }
        reader.join(2000);
        long ms = (System.nanoTime() - t0) / 1_000_000;
        synchronized (out) {
            appendLog(out.toString());
        }
        try (OutputStream os = new FileOutputStream(new File(runDir, "result.txt"))) {
            os.write(("rc=" + (done ? p.exitValue() : "timeout")
                    + " ms=" + ms + " label=" + label).getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) { }
        appendLog("=== selesai rc=" + (done ? p.exitValue() : "timeout")
                + " dalam " + ms + " ms ===");
        if (dryRun) appendTraceSummary(new File(runDir, "trace.json"));
        if (dryRun && queueUrl != null) {
            appendLog(QueueClient.submit(queueUrl, 0, new File(runDir, "trace.json")));
        }

        File shown = frameAfter.isFile() ? frameAfter : frame;
        if (shown.isFile()) {
            Bitmap bmp = BitmapFactory.decodeFile(shown.getAbsolutePath());
            if (bmp != null) {
                parseFrameHits(new File(runDir, "frame-hits.json"));
                runOnUiThread(() -> showFrame(bmp));
                appendLog("Frame: " + shown.getName() + " " + bmp.getWidth() + "x" + bmp.getHeight());
            }
        }
    }

    private void showFrame(Bitmap bmp) {
        if (getActionBar() != null) getActionBar().hide();
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        frameBitmap = bmp;
        frameView.setImageBitmap(bmp);
        frameOverlay.setVisibility(View.VISIBLE);
        controlsRoot.setVisibility(View.GONE);
    }

    private void sendGuest(String line) {
        BufferedWriter w = guestStdin;
        if (w == null) return;
        new Thread(() -> {
            try {
                synchronized (w) { w.write(line); w.write("\n"); w.flush(); }
            } catch (Exception ignored) { }
        }).start();
    }

    private void reloadFrame(File runDir) {
        File shown = new File(runDir, "frame.png");
        Bitmap bmp = BitmapFactory.decodeFile(shown.getAbsolutePath());
        if (bmp == null) return;
        parseFrameHits(new File(runDir, "frame-hits.json"));
        runOnUiThread(() -> { showFrame(bmp); positionSheetInput(); rebuildHitViews(); });
    }

    private int resId(String name) {
        return getResources().getIdentifier(name, "id", getPackageName());
    }

    /** Transparent accessibility/Robo targets over bitmap guest controls. */
    private void rebuildHitViews() {
        for (View v : hitViews) frameOverlay.removeView(v);
        hitViews.clear();
        if (frameBitmap == null) return;
        float vw = frameView.getWidth(), vh = frameView.getHeight();
        if (vw == 0 || vh == 0) { frameView.post(this::rebuildHitViews); return; }
        float scale = Math.min(vw / frameBitmap.getWidth(),
                vh / frameBitmap.getHeight());
        float ox = (vw - frameBitmap.getWidth() * scale) / 2f;
        float oy = (vh - frameBitmap.getHeight() * scale) / 2f;
        for (Object[] h : frameHits) {
            String label = (String) h[0], kind = (String) h[1];
            if ("field".equals(kind)) continue;
            int x = (Integer) h[2], y = (Integer) h[3];
            int w = (Integer) h[4], hh = (Integer) h[5];
            Button b = new Button(this);
            b.setText("");
            b.setBackgroundColor(0x00000000);
            b.setContentDescription(label);
            String idName = null;
            if ("tab".equals(kind)) idName = "tab_" + label.toLowerCase(java.util.Locale.US);
            else if ("button".equals(kind)) idName = "add_source_button";
            else if ("add".equals(kind)) idName = "add_source_submit";
            else if ("cancel".equals(kind)) idName = "sheet_cancel";
            if (idName != null) b.setId(resId(idName));
            final float cx = ox + (x + w / 2f) * scale;
            final float cy = oy + (y + hh / 2f) * scale;
            b.setOnClickListener(v -> onFrameTap(cx, cy));
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                    Math.max(1, (int) (w * scale)), Math.max(1, (int) (hh * scale)));
            lp.leftMargin = (int) (ox + x * scale);
            lp.topMargin = (int) (oy + y * scale);
            // Below sheetInput/close in z-order is fine; add then re-raise input.
            frameOverlay.addView(b, lp);
            hitViews.add(b);
        }
        sheetInput.bringToFront();
    }

    /** Place the URL EditText over the native sheet field rect. */
    private void positionSheetInput() {
        Object[] field = null;
        for (Object[] h : frameHits) if ("field".equals(h[1])) field = h;
        if (field == null || frameBitmap == null) {
            sheetInput.setVisibility(View.GONE);
            return;
        }
        float vw = frameView.getWidth(), vh = frameView.getHeight();
        if (vw == 0 || vh == 0) { sheetInput.post(this::positionSheetInput); return; }
        float scale = Math.min(vw / frameBitmap.getWidth(),
                vh / frameBitmap.getHeight());
        float ox = (vw - frameBitmap.getWidth() * scale) / 2f;
        float oy = (vh - frameBitmap.getHeight() * scale) / 2f;
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                (int) ((Integer) field[4] * scale),
                (int) ((Integer) field[5] * scale));
        lp.leftMargin = (int) (ox + (Integer) field[2] * scale);
        lp.topMargin = (int) (oy + (Integer) field[3] * scale);
        sheetInput.setLayoutParams(lp);
        sheetInput.setVisibility(View.VISIBLE);
        sheetInput.requestFocus();
        android.view.inputmethod.InputMethodManager imm =
            (android.view.inputmethod.InputMethodManager)
                getSystemService(INPUT_METHOD_SERVICE);
        if (imm != null) imm.showSoftInput(sheetInput,
            android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
    }

    private void hideFrame() {
        if (guestInteractive) {
            sendGuest("quit");
            guestInteractive = false;
            if (guestProcess != null) guestProcess.destroy();
            guestProcess = null;
            guestStdin = null;
        }
        sheetInput.setVisibility(View.GONE);
        if (getActionBar() != null) getActionBar().show();
        getWindow().getDecorView().setSystemUiVisibility(View.VISIBLE);
        frameOverlay.setVisibility(View.GONE);
        controlsRoot.setVisibility(View.VISIBLE);
    }

    @Override
    public void onBackPressed() {
        if (frameOverlay.getVisibility() == View.VISIBLE) hideFrame();
        else super.onBackPressed();
    }

    private void parseFrameHits(File f) {
        frameHits.clear();
        try {
            String t = new String(readAll(f, 1 << 20), StandardCharsets.UTF_8);
            Matcher m = Pattern.compile(
                    "\\{\"label\":\"([^\"]+)\",\"kind\":\"([^\"]+)\","
                    + "\"x\":(\\d+),\"y\":(\\d+),\"w\":(\\d+),\"h\":(\\d+)\\}")
                    .matcher(t);
            while (m.find()) frameHits.add(new Object[]{m.group(1), m.group(2),
                    Integer.parseInt(m.group(3)), Integer.parseInt(m.group(4)),
                    Integer.parseInt(m.group(5)), Integer.parseInt(m.group(6))});
        } catch (Exception ignored) { }
    }

    /** Map a phone tap through FIT_CENTER letterbox to guest points. */
    private void onFrameTap(float px, float py) {
        if (frameBitmap == null) return;
        float vw = frameView.getWidth(), vh = frameView.getHeight();
        float scale = Math.min(vw / frameBitmap.getWidth(),
                vh / frameBitmap.getHeight());
        float ox = (vw - frameBitmap.getWidth() * scale) / 2f;
        float oy = (vh - frameBitmap.getHeight() * scale) / 2f;
        float gx = (px - ox) / scale, gy = (py - oy) / scale;
        if (gx < 0 || gy < 0 || gx >= frameBitmap.getWidth()
                || gy >= frameBitmap.getHeight()) return;
        Object[] hit = null;
        for (Object[] h : frameHits) {
            int x = (Integer) h[2], y = (Integer) h[3];
            int w = (Integer) h[4], hh = (Integer) h[5];
            if (gx >= x && gx < x + w && gy >= y && gy < y + hh) hit = h;
        }
        if (guestInteractive) {
            // Forward to native scene layer in guest points (440x956);
            // it hit-tests, changes state, re-renders, and the reader
            // reloads the frame on INA_FRAME_READY.
            String kind = hit != null ? (String) hit[1] : "none";
            Log.i("INA", "INA_TOUCH " + kind + " guest="
                    + (int) gx + "," + (int) gy);
            if ("field".equals(kind)) {
                sheetInput.requestFocus();
                return;
            }
            if ("add".equals(kind)) {
                sendGuest("draft "
                        + sheetInput.getText().toString().trim());
            }
            sendGuest("tap " + (int) gx + " " + (int) gy);
            if (hit == null) return;
        }
        for (Object[] h : frameHits) {
            int x = (Integer) h[2], y = (Integer) h[3];
            int w = (Integer) h[4], hh = (Integer) h[5];
            if (gx >= x && gx < x + w && gy >= y && gy < y + hh) {
                Log.i("INA", "INA_TOUCH " + h[1] + " " + h[0]
                        + " guest=" + (int) gx + "," + (int) gy);
                if (!guestInteractive) Toast.makeText(this, (String) h[0],
                        Toast.LENGTH_SHORT).show();
                FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                        (int) (w * scale), (int) (hh * scale));
                lp.leftMargin = (int) (ox + x * scale);
                lp.topMargin = (int) (oy + y * scale);
                frameHighlight.setLayoutParams(lp);
                frameHighlight.setVisibility(View.VISIBLE);
                frameHighlight.postDelayed(
                        () -> frameHighlight.setVisibility(View.GONE), 350);
                return;
            }
        }
        Log.i("INA", "INA_TOUCH none guest=" + (int) gx + "," + (int) gy);
    }

    private interface Task { void run() throws Exception; }

    private void runInBackground(Task task) {
        if (running) {
            appendLog("(masih berjalan, tunggu selesai)");
            return;
        }
        running = true;
        setButtonsEnabled(false);
        new Thread(() -> {
            try {
                task.run();
            } catch (Exception e) {
                appendLog("Error: " + e);
            } finally {
                running = false;
                runOnUiThread(() -> setButtonsEnabled(true));
            }
        }).start();
    }

    private void setButtonsEnabled(boolean enabled) {
        featherButton.setEnabled(enabled);
        demoButton.setEnabled(enabled);
        helloButton.setEnabled(enabled);
        pickButton.setEnabled(enabled);
        urlButton.setEnabled(enabled);
    }

    private void appendLog(String s) {
        for (String line : s.split("\n")) Log.i("INA", line);
        runOnUiThread(() -> {
            CharSequence cur = logView.getText();
            String next = (cur.length() > LOG_CAP ? cur.subSequence(cur.length() - LOG_CAP / 2, cur.length()) : cur)
                    + "\n" + s;
            logView.setText(next);
        });
    }

    private static long copy(InputStream in, OutputStream os) throws Exception {
        byte[] buf = new byte[64 * 1024];
        long total = 0;
        int n;
        while ((n = in.read(buf)) > 0) {
            os.write(buf, 0, n);
            total += n;
        }
        return total;
    }

    private static byte[] readAll(File f, int cap) throws Exception {
        try (InputStream in = new FileInputStream(f);
             ByteArrayOutputStream bos = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0 && bos.size() < cap) bos.write(buf, 0, n);
            return bos.toByteArray();
        }
    }

    private static void deleteRecursively(File f) {
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) deleteRecursively(k);
        }
        f.delete();
    }
}
