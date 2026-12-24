package dev.ina.iosnative;

import java.io.File;
import java.io.FileInputStream;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Kirim hasil uji link IPA ke antrean missing Worker tracing.
 *
 * Tanpa token apa pun di APK: POST publik ke /api/ipa-queue, Worker yang
 * memvalidasi (https, cryptid 0), rate-limit, dan dedupe. GitHub Actions
 * menarik antrean itu (OIDC) dan membuat issue missing-queue untuk Muse.
 * Panggil dari thread latar sesudah dry-run selesai, mis.:
 *   String hasil = QueueClient.submit(url, cryptid, traceFile);
 * lalu tampilkan hasil di log (berisi id antrean / issue_url bila dedupe).
 */
public final class QueueClient {
    private static final String ENDPOINT =
            "https://idroid-tracing.tbadfellas.workers.dev/api/ipa-queue";
    private static final int MAX_MISSING = 3000;

    private QueueClient() {}

    public static String submit(String sourceUrl, int cryptid, File traceFile) {
        try {
            String trace = "";
            if (traceFile != null && traceFile.isFile()) {
                trace = new String(readAll(traceFile, 8 << 20), StandardCharsets.UTF_8);
            }
            List<String> missing = new ArrayList<>();
            Matcher miss = Pattern.compile(
                    "\"missing\": \\[(.*?)\\],\\s*\"totals\"", Pattern.DOTALL).matcher(trace);
            if (miss.find()) {
                Matcher names = Pattern.compile("\"name\": \"([^\"]+)\"").matcher(miss.group(1));
                while (names.find() && missing.size() < MAX_MISSING) missing.add(names.group(1));
            }
            List<String> frameworks = new ArrayList<>();
            Matcher fw = Pattern.compile(
                    "\"frameworks\": \\[(.*?)\\],\\s*\"symbols\"", Pattern.DOTALL).matcher(trace);
            if (fw.find()) {
                Matcher names = Pattern.compile("\"name\": \"([^\"]+)\"").matcher(fw.group(1));
                while (names.find() && frameworks.size() < 200) frameworks.add(names.group(1));
            }
            int symbols = 0;
            Matcher tot = Pattern.compile("\"symbols\": (\\d+)").matcher(trace);
            // totals ada di akhir trace; ambil kemunculan terakhir.
            while (tot.find()) symbols = Integer.parseInt(tot.group(1));

            StringBuilder body = new StringBuilder();
            body.append("{\"submitted_by\":\"apk\"");
            body.append(",\"source_url\":").append(jsonString(sourceUrl));
            body.append(",\"cryptid\":").append(cryptid < 0 ? 0 : cryptid);
            body.append(",\"app\":{\"name\":").append(jsonString(appNameFromUrl(sourceUrl)))
                    .append(",\"bundle_id\":\"\",\"version\":\"\"}");
            body.append(",\"symbols\":").append(symbols);
            body.append(",\"frameworks\":").append(jsonArray(frameworks));
            body.append(",\"missing_names\":").append(jsonArray(missing));
            body.append("}");

            HttpURLConnection c = (HttpURLConnection) new URL(ENDPOINT).openConnection();
            c.setConnectTimeout(20_000);
            c.setReadTimeout(30_000);
            c.setRequestMethod("POST");
            c.setRequestProperty("Content-Type", "application/json");
            c.setRequestProperty("User-Agent", "ina-apk-queue/1");
            c.setDoOutput(true);
            try (OutputStream os = c.getOutputStream()) {
                os.write(body.toString().getBytes(StandardCharsets.UTF_8));
            }
            int code = c.getResponseCode();
            InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream();
            String resp = in == null ? "" : new String(readAll(in, 64 << 10), StandardCharsets.UTF_8);
            return "Antrean missing: HTTP " + code + " " + resp.replaceAll("\\s+", " ").trim();
        } catch (Exception e) {
            return "Antrean missing gagal terkirim: " + e;
        }
    }

    private static String appNameFromUrl(String url) {
        try {
            String path = new URL(url).getPath();
            String name = path.substring(path.lastIndexOf('/') + 1);
            if (name.toLowerCase().endsWith(".ipa")) name = name.substring(0, name.length() - 4);
            return name.isEmpty() ? "IPA" : name;
        } catch (Exception e) {
            return "IPA";
        }
    }

    private static String jsonString(String s) {
        StringBuilder out = new StringBuilder("\"");
        for (char ch : (s == null ? "" : s).toCharArray()) {
            if (ch == '"' || ch == '\\') out.append('\\').append(ch);
            else if (ch < 0x20) out.append(String.format("\\u%04x", (int) ch));
            else out.append(ch);
        }
        return out.append('"').toString();
    }

    private static String jsonArray(List<String> items) {
        StringBuilder out = new StringBuilder("[");
        for (int i = 0; i < items.size(); i++) {
            if (i > 0) out.append(',');
            out.append(jsonString(items.get(i)));
        }
        return out.append(']').toString();
    }

    private static byte[] readAll(File f, int cap) throws Exception {
        try (InputStream in = new FileInputStream(f)) {
            return readAll(in, cap);
        }
    }

    private static byte[] readAll(InputStream in, int cap) throws Exception {
        ByteArrayOutputStream bos = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) > 0 && bos.size() < cap) bos.write(buf, 0, n);
        return bos.toByteArray();
    }
}
