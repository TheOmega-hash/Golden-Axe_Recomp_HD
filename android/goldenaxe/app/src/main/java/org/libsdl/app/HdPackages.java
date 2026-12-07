package org.libsdl.app;

import android.content.Context;
import org.json.JSONObject;
import java.io.*;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.HashSet;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Optional installer: the package never contains the ROM. */
final class HdPackages {
    static final String MANIFEST = "https://raw.githubusercontent.com/TheOmega-hash/Golden-Axe-HD-Assets/main/manifest.json";
    private static final String RELEASE_PREFIX = "https://github.com/TheOmega-hash/Golden-Axe-HD-Assets/releases/download/";
    private static final String[] FOLDERS = {"hd_bg_v8", "hdobj", "hd_tex", "menu"};
    private static final long MAX_DOWNLOAD = 512L * 1024 * 1024;
    private static final long MAX_UNPACKED = 1024L * 1024 * 1024;
    interface Progress { void update(String message); }

    private static HttpURLConnection connect(String url) throws Exception {
        if (!url.startsWith("https://")) throw new IOException("Somente HTTPS é permitido.");
        HttpURLConnection c = (HttpURLConnection)new URL(url).openConnection();
        c.setConnectTimeout(20000); c.setReadTimeout(60000);
        c.setRequestProperty("User-Agent", "Golden-Axe-Recomp-HD");
        int code = c.getResponseCode();
        if (code != 200) { c.disconnect(); throw new IOException("Download indisponível (HTTP " + code + ")."); }
        return c;
    }
    static void install(Context context, Progress progress) throws Exception {
        progress.update("Consultando pacote HD...");
        HttpURLConnection meta = connect(MANIFEST);
        ByteArrayOutputStream json = new ByteArrayOutputStream();
        try (InputStream in = meta.getInputStream()) {
            byte[] b = new byte[4096]; int n;
            while ((n = in.read(b)) != -1) { if (json.size() + n > 65536) throw new IOException("Manifesto muito grande."); json.write(b, 0, n); }
        } finally { meta.disconnect(); }
        JSONObject p = new JSONObject(json.toString("UTF-8")).getJSONObject("textures");
        String url = p.getString("url"), sha = p.getString("sha256").toLowerCase(java.util.Locale.ROOT), version = p.getString("version");
        long expected = p.getLong("size");
        if (!url.startsWith(RELEASE_PREFIX) || !sha.matches("[0-9a-f]{64}") || expected < 1 || expected > MAX_DOWNLOAD)
            throw new IOException("Manifesto de texturas inválido.");
        File base = context.getExternalFilesDir(null); if (base == null) base = context.getFilesDir();
        File tmp = Files.createTempDirectory(base.toPath(), "hd-download-").toFile();
        File archive = new File(tmp, "pacote.zip"), extracted = new File(tmp, "extraido");
        boolean preserveBackup = false;
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256"); long received = 0;
            HttpURLConnection dl = connect(url);
            try (InputStream in = dl.getInputStream(); FileOutputStream out = new FileOutputStream(archive)) {
                byte[] buf = new byte[65536]; int n, last = -1;
                while ((n = in.read(buf)) != -1) {
                    received += n; if (received > expected || received > MAX_DOWNLOAD) throw new IOException("Pacote maior que o esperado.");
                    digest.update(buf, 0, n); out.write(buf, 0, n);
                    int pct = (int)(received * 100 / expected); if (pct != last) { progress.update("Baixando texturas: " + pct + "%"); last = pct; }
                }
            } finally { dl.disconnect(); }
            StringBuilder hex = new StringBuilder(); for (byte x : digest.digest()) hex.append(String.format(java.util.Locale.ROOT, "%02x", x & 255));
            if (received != expected || !hex.toString().equals(sha)) throw new IOException("Verificação do pacote HD falhou.");
            progress.update("Instalando texturas...");
            Set<String> names = new HashSet<>(); long unpacked = 0; int count = 0;
            try (ZipInputStream zip = new ZipInputStream(new FileInputStream(archive))) {
                ZipEntry e; byte[] buf = new byte[65536];
                while ((e = zip.getNextEntry()) != null) {
                    String name = e.getName();
                    if (e.isDirectory()) continue;
                    if (++count > 10000 || !names.add(name) || name.contains("\\") || name.contains("..") ||
                        !name.matches("data/(hd_bg_v8|hdobj|hd_tex|menu)/[A-Za-z0-9_./-]+\\.(png|txt|ref)"))
                        throw new IOException("O pacote contém um caminho inválido.");
                    File dest = new File(extracted, name);
                    if (!dest.getCanonicalPath().startsWith(extracted.getCanonicalPath() + File.separator)) throw new IOException("Caminho inválido.");
                    if (!dest.getParentFile().isDirectory() && !dest.getParentFile().mkdirs()) throw new IOException("Falha ao criar pasta.");
                    try (FileOutputStream out = new FileOutputStream(dest)) {
                        int n; while ((n = zip.read(buf)) != -1) { unpacked += n; if (unpacked > MAX_UNPACKED) throw new IOException("Pacote descompactado muito grande."); out.write(buf, 0, n); }
                    }
                }
            }
            File data = new File(base, "data"), incoming = new File(extracted, "data"), backup = new File(tmp, "backup");
            if (!data.isDirectory() && !data.mkdirs()) throw new IOException("Falha ao criar pasta de dados.");
            if (!backup.mkdirs()) throw new IOException("Falha ao preparar instalação.");
            for (String folder : FOLDERS) if (!new File(incoming, folder).isDirectory()) throw new IOException("Pacote HD incompleto.");
            int moved = 0;
            try {
                for (String folder : FOLDERS) {
                    File old = new File(data, folder), saved = new File(backup, folder), fresh = new File(incoming, folder);
                    if (old.exists()) Files.move(old.toPath(), saved.toPath());
                    try { Files.move(fresh.toPath(), old.toPath()); }
                    catch (Exception e) { if (saved.exists()) { try { Files.move(saved.toPath(), old.toPath()); } catch (Exception restore) { preserveBackup = true; } } throw e; }
                    moved++;
                }
            } catch (Exception e) {
                for (int i = moved - 1; i >= 0; i--) {
                    File installed = new File(data, FOLDERS[i]), saved = new File(backup, FOLDERS[i]);
                    deleteTree(installed); if (saved.exists()) { try { Files.move(saved.toPath(), installed.toPath()); } catch (Exception restore) { preserveBackup = true; } }
                }
                throw e;
            }
            progress.update("Texturas " + version + " instaladas.");
        } finally { if (!preserveBackup) deleteTree(tmp); }
    }
    private static void deleteTree(File f) {
        if (f.isDirectory()) { File[] children = f.listFiles(); if (children != null) for (File c : children) deleteTree(c); }
        f.delete();
    }
}
