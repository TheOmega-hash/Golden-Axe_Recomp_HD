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
        if (state != null) return;
        if (romFile().isFile()) {
            new AlertDialog.Builder(this).setTitle("Golden Axe Recomp HD")
                .setMessage("Usar a ROM já selecionada ou escolher outra?")
                .setPositiveButton("Jogar", (dialog, which) -> startGame())
                .setNeutralButton("Escolher ROM", (dialog, which) -> pickRom())
                .setNegativeButton("Sair", (dialog, which) -> finish())
                .setOnCancelListener(dialog -> finish()).show();
        } else {
            new AlertDialog.Builder(this).setTitle("Selecione sua ROM")
                .setMessage("Escolha uma cópia própria do Golden Axe para Mega Drive, em formato BIN sem cabeçalho de 512 KB. O jogo não acompanha o aplicativo.")
                .setPositiveButton("Escolher arquivo", (dialog, which) -> pickRom())
                .setNegativeButton("Sair", (dialog, which) -> finish())
                .setOnCancelListener(dialog -> finish()).show();
        }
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
