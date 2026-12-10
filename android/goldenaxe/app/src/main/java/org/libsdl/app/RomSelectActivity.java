package org.libsdl.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.widget.Toast;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.zip.CRC32;

/* Chooses a local ROM before starting SDL; the APK does not contain the game. */
public final class RomSelectActivity extends Activity {
    private static final int PICK_ROM = 81;
    private static final long ROM_SIZE = 524288;
    /* Only revision 00 works: the recompiled code reads the game data at fixed ROM addresses,
     * so Rev A, hacks and trainers pass the size/header checks and crash after the SEGA logo. */
    private static final long ROM_CRC = 0xE8182B90L;
    private static long crc32(File f) throws Exception {
        CRC32 c = new CRC32();
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] b = new byte[32768]; int n;
            while ((n = in.read(b)) != -1) c.update(b, 0, n);
        }
        return c.getValue();
    }
    private static String wrongRom(long crc) {
        return String.format("This ROM is not supported (CRC32 %08X).\n\n"
            + "Golden Axe Recomp needs Golden Axe (World), revision 00: CRC32 E8182B90, 512 KB BIN without header.\n\n"
            + "Other revisions (Rev A), hacks and trainers do not work: the recompiled code expects the data of revision 00.", crc);
    }
    private File romFile() {
        File base = getExternalFilesDir(null);
        if (base == null) base = getFilesDir();
        return new File(new File(base, "rom"), "Golden_Axe.bin");
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (oldHdPack()) askHdUpdate(); else showMenu();
        checkForUpdate();
    }
    private void showMenu() {
        String[] choices = {"Play", "Download or update HD textures", "Choose ROM", "Exit"};
        new AlertDialog.Builder(this).setTitle("Golden Axe Recomp HD")
            .setItems(choices, (dialog, which) -> {
                switch (which) {
                    case 0:
                        if (!romFile().isFile()) { pickRom(); break; }
                        long crc;
                        try { crc = crc32(romFile()); } catch (Exception e) { crc = -1; }
                        if (crc == ROM_CRC) startGame(); else error(wrongRom(crc & 0xFFFFFFFFL));
                        break;
                    case 1: downloadHd(); break;
                    case 2: pickRom(); break;
                    default: finish();
                }
            }).setOnCancelListener(dialog -> finish()).show();
    }
    /* Texture pack N carries data/hdobj/pack-N.txt: an installed older pack lacks it. */
    private boolean oldHdPack() {
        File base = getExternalFilesDir(null);
        if (base == null) base = getFilesDir();
        File hdobj = new File(new File(base, "data"), "hdobj");
        return hdobj.isDirectory() && !new File(hdobj, "pack-2.txt").isFile();
    }
    private void askHdUpdate() {
        new AlertDialog.Builder(this).setTitle("HD textures update")
            .setMessage("New HD textures are available (Gilius lightning in HD). Download now?")
            .setPositiveButton("Download", (d, w) -> downloadHd())
            .setNegativeButton("Later", (d, w) -> showMenu())
            .setOnCancelListener(d -> showMenu()).show();
    }
    private void downloadHd() {
        android.app.ProgressDialog progress = new android.app.ProgressDialog(this);
        progress.setMessage("Preparing download..."); progress.setCancelable(false); progress.show();
        new Thread(() -> {
            try {
                HdPackages.install(this, message -> runOnUiThread(() -> progress.setMessage(message)));
                runOnUiThread(() -> { progress.dismiss(); new AlertDialog.Builder(this).setMessage("HD textures installed.")
                    .setPositiveButton("OK", (d, w) -> showMenu()).show(); });
            } catch (Exception e) {
                runOnUiThread(() -> { progress.dismiss(); new AlertDialog.Builder(this).setTitle("Download unavailable")
                    .setMessage("Could not install the textures: " + e.getMessage())
                    .setPositiveButton("OK", (d, w) -> showMenu()).show(); });
            }
        }).start();
    }
    /* Silently check in the background; an unavailable network never blocks the game. */
    private void checkForUpdate() {
        new Thread(() -> {
            try {
                java.net.HttpURLConnection c = (java.net.HttpURLConnection)new java.net.URL("https://api.github.com/repos/TheOmega-hash/Golden-Axe_Recomp_HD/releases/latest").openConnection();
                c.setRequestProperty("User-Agent", "Golden-Axe-Recomp-HD");
                c.setConnectTimeout(10000); c.setReadTimeout(15000);
                org.json.JSONObject release;
                try (InputStream in = c.getInputStream(); java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream()) {
                    byte[] b = new byte[4096]; int n;
                    while ((n = in.read(b)) != -1) { if (bytes.size() + n > 262144) throw new Exception("Response too large"); bytes.write(b, 0, n); }
                    release = new org.json.JSONObject(bytes.toString("UTF-8"));
                } finally { c.disconnect(); }
                String tag = release.getString("tag_name");
                String current = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
                if (!UpdateVersion.isNewer(tag, current)) return;
                org.json.JSONArray assets = release.getJSONArray("assets"); String found = null;
                for (int i = 0; i < assets.length(); i++) {
                    org.json.JSONObject asset = assets.getJSONObject(i);
                    String name = asset.getString("name"), url = asset.getString("browser_download_url");
                    if (name.toLowerCase(java.util.Locale.ROOT).endsWith(".apk") && url.startsWith("https://github.com/TheOmega-hash/Golden-Axe_Recomp_HD/releases/download/")) { found = url; break; }
                }
                if (found == null) return;
                final String url = found;
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    String lang = java.util.Locale.getDefault().getLanguage();
                    int l = lang.equals("pt") ? 0 : lang.equals("es") ? 2 : lang.equals("fr") ? 3 : 1;
                    String[] titles = {"Nova versão disponível", "New version available", "Nueva versión disponible", "Nouvelle version disponible"};
                    String[] messages = {"A versão %s está disponível. Baixar agora?", "Version %s is available. Download now?", "La versión %s está disponible. ¿Descargar ahora?", "La version %s est disponible. Télécharger maintenant ?"};
                    String[] yes = {"Baixar", "Download", "Descargar", "Télécharger"};
                    String[] no = {"Agora não", "Not now", "Ahora no", "Plus tard"};
                    new AlertDialog.Builder(this).setTitle(titles[l]).setMessage(String.format(messages[l], tag))
                        .setPositiveButton(yes[l], (d,w) -> {
                            try {
                                android.app.DownloadManager.Request request = new android.app.DownloadManager.Request(Uri.parse(url));
                                request.setTitle("Golden Axe Recomp HD " + tag).setNotificationVisibility(android.app.DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
                                request.setDestinationInExternalPublicDir(android.os.Environment.DIRECTORY_DOWNLOADS, "Golden-Axe-Recomp-HD-" + tag.replaceAll("[^a-zA-Z0-9._-]", "_") + ".apk");
                                ((android.app.DownloadManager)getSystemService(DOWNLOAD_SERVICE)).enqueue(request);
                                Toast.makeText(this, new String[]{"Download iniciado.", "Download started.", "Descarga iniciada.", "Téléchargement lancé."}[l], Toast.LENGTH_LONG).show();
                            } catch (Exception e) { Toast.makeText(this, new String[]{"Não foi possível iniciar o download.", "Could not start the download.", "No se pudo iniciar la descarga.", "Impossible de lancer le téléchargement."}[l], Toast.LENGTH_LONG).show(); }
                        }).setNegativeButton(no[l], null).show();
                });
            } catch (Exception ignored) { /* offline, rate limited, or malformed response */ }
        }).start();
    }
    private void pickRom() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try { startActivityForResult(i, PICK_ROM); }
        catch (Exception e) { error("Could not open the file picker."); }
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_ROM) return;
        if (result != RESULT_OK || data == null || data.getData() == null) { finish(); return; }
        File target = romFile();
        File dir = target.getParentFile();
        File part = new File(dir, "Golden_Axe.bin.part");
        try {
            if (!dir.isDirectory() && !dir.mkdirs()) throw new Exception("Could not create the app folder.");
            long count = 0;
            try (InputStream in = getContentResolver().openInputStream(data.getData());
                 FileOutputStream out = new FileOutputStream(part)) {
                if (in == null) throw new Exception("Could not read the selected file.");
                byte[] buf = new byte[32768]; int n;
                while ((n = in.read(buf)) != -1) {
                    count += n;
                    if (count > ROM_SIZE) throw new Exception("The ROM must be 512 KB in plain BIN format (no header).");
                    out.write(buf, 0, n);
                }
            }
            if (count != ROM_SIZE) throw new Exception("The ROM must be 512 KB in plain BIN format (no header).");
            try (FileInputStream in = new FileInputStream(part)) {
                if (in.skip(0x100) != 0x100 || in.read() != 'S' || in.read() != 'E' || in.read() != 'G' || in.read() != 'A')
                    throw new Exception("Invalid file: Mega Drive header not found.");
            }
            long crc = crc32(part);
            if (crc != ROM_CRC) throw new Exception(wrongRom(crc));
            Files.move(part.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING);
            startGame();
        } catch (Exception e) {
            part.delete();
            error(e.getMessage() == null ? "Could not import the ROM." : e.getMessage());
        }
    }
    private void error(String message) {
        new AlertDialog.Builder(this).setTitle("ROM not imported").setMessage(message)
            .setPositiveButton("Try again", (d, w) -> pickRom())
            .setNegativeButton("Exit", (d, w) -> finish()).setOnCancelListener(d -> finish()).show();
    }
    private void startGame() {
        startActivity(new Intent(this, SDLActivity.class));
        finish();
    }
}
