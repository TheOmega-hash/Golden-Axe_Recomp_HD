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

/** Escolhe uma ROM local antes de iniciar o SDL; o APK não contém o jogo. */
public final class RomSelectActivity extends Activity {
    private static final int PICK_ROM = 81;
    private static final long ROM_SIZE = 524288;
    private File romFile() {
        File base = getExternalFilesDir(null);
        if (base == null) base = getFilesDir();
        return new File(new File(base, "rom"), "Golden_Axe.bin");
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        showMenu();
    }
    private void showMenu() {
        String[] choices = {"Jogar", "Baixar ou atualizar texturas HD", "Novas versões", "Escolher ROM", "Sair"};
        new AlertDialog.Builder(this).setTitle("Golden Axe Recomp HD")
            .setItems(choices, (dialog, which) -> {
                switch (which) {
                    case 0: if (romFile().isFile()) startGame(); else pickRom(); break;
                    case 1: downloadHd(); break;
                    case 2: openReleases(); break;
                    case 3: pickRom(); break;
                    default: finish();
                }
            }).setOnCancelListener(dialog -> finish()).show();
    }
    private void downloadHd() {
        android.app.ProgressDialog progress = new android.app.ProgressDialog(this);
        progress.setMessage("Preparando download..."); progress.setCancelable(false); progress.show();
        new Thread(() -> {
            try {
                HdPackages.install(this, message -> runOnUiThread(() -> progress.setMessage(message)));
                runOnUiThread(() -> { progress.dismiss(); new AlertDialog.Builder(this).setMessage("Texturas HD instaladas.")
                    .setPositiveButton("OK", (d, w) -> showMenu()).show(); });
            } catch (Exception e) {
                runOnUiThread(() -> { progress.dismiss(); new AlertDialog.Builder(this).setTitle("Download indisponível")
                    .setMessage("Não foi possível instalar as texturas: " + e.getMessage())
                    .setPositiveButton("OK", (d, w) -> showMenu()).show(); });
            }
        }).start();
    }
    private void openReleases() {
        try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/TheOmega-hash/Golden-Axe_Recomp_HD/releases"))); }
        catch (Exception e) { Toast.makeText(this, "Não foi possível abrir as versões.", Toast.LENGTH_LONG).show(); }
        showMenu();
    }
    private void pickRom() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try { startActivityForResult(i, PICK_ROM); }
        catch (Exception e) { error("Não foi possível abrir o seletor de arquivos."); }
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_ROM) return;
        if (result != RESULT_OK || data == null || data.getData() == null) { finish(); return; }
        File target = romFile();
        File dir = target.getParentFile();
        File part = new File(dir, "Golden_Axe.bin.part");
        try {
            if (!dir.isDirectory() && !dir.mkdirs()) throw new Exception("Não foi possível criar a pasta do aplicativo.");
            long count = 0;
            try (InputStream in = getContentResolver().openInputStream(data.getData());
                 FileOutputStream out = new FileOutputStream(part)) {
                if (in == null) throw new Exception("Não foi possível ler o arquivo escolhido.");
                byte[] buf = new byte[32768]; int n;
                while ((n = in.read(buf)) != -1) {
                    count += n;
                    if (count > ROM_SIZE) throw new Exception("A ROM precisa ter 512 KB e estar em formato BIN sem cabeçalho.");
                    out.write(buf, 0, n);
                }
            }
            if (count != ROM_SIZE) throw new Exception("A ROM precisa ter 512 KB e estar em formato BIN sem cabeçalho.");
            try (FileInputStream in = new FileInputStream(part)) {
                if (in.skip(0x100) != 0x100 || in.read() != 'S' || in.read() != 'E' || in.read() != 'G' || in.read() != 'A')
                    throw new Exception("Arquivo inválido: cabeçalho de Mega Drive não encontrado.");
            }
            Files.move(part.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING);
            startGame();
        } catch (Exception e) {
            part.delete();
            error(e.getMessage() == null ? "Não foi possível importar a ROM." : e.getMessage());
        }
    }
    private void error(String message) {
        new AlertDialog.Builder(this).setTitle("ROM não importada").setMessage(message)
            .setPositiveButton("Tentar novamente", (d, w) -> pickRom())
            .setNegativeButton("Sair", (d, w) -> finish()).setOnCancelListener(d -> finish()).show();
    }
    private void startGame() {
        startActivity(new Intent(this, SDLActivity.class));
        finish();
    }
}
