package dev.grav

import com.intellij.openapi.application.PathManager
import org.jetbrains.plugins.textmate.api.TextMateBundleProvider
import java.io.File
import java.nio.file.Path

/**
 * Coloring for `.grav` files (and Apogee view templates, where they are opened
 * with the TextMate file type) comes from the same TextMate grammars as VS Code's
 * (editors/grammar/build.py, tested against fixtures in VS Code's engine). The
 * plugin carries the bundle (editors/jetbrains/textmate) and unpacks it into the
 * IDE's system folder, again when a new plugin brings another.
 */
class GravTextMateBundleProvider : TextMateBundleProvider {
    override fun getBundles(): List<TextMateBundleProvider.PluginBundle> =
        listOf(TextMateBundleProvider.PluginBundle("Grav", unpack()))

    @Synchronized
    private fun unpack(): Path {
        val dir = File(PathManager.getSystemPath(), "grav-textmate")
        for (name in FILES) {
            val bytes = GravTextMateBundleProvider::class.java.getResourceAsStream("/grav-textmate/$name")?.use { it.readBytes() }
                ?: error("the plugin is missing grav-textmate/$name")
            val out = File(dir, name)
            if (!out.isFile || out.length() != bytes.size.toLong() || !out.readBytes().contentEquals(bytes)) {
                dir.mkdirs()
                out.writeBytes(bytes)
            }
        }
        return dir.toPath()
    }

    private companion object {
        val FILES = listOf(
            "package.json", "grav.tmLanguage.json", "language-configuration.json",
            "grav-template.tmLanguage.json", "template-language-configuration.json",
        )
    }
}
