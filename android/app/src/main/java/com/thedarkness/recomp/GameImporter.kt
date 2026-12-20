package com.thedarkness.recomp

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import java.io.File
import java.io.FileOutputStream
import java.util.concurrent.atomic.AtomicBoolean

object GameImporter {

    data class Progress(
        val filesDone: Int,
        val totalFiles: Int,
        val currentName: String,
        val bytesCopied: Long,
        val skippedFiles: Int
    )

    data class Result(
        val copied: Int,
        val skipped: Int,
        val failed: Int,
        val totalBytes: Long,
        val targetDir: File,
        val cancelled: Boolean
    )

    private data class DocEntry(
        val uri: Uri,
        val relPath: String,
        val size: Long
    )

    /** Best directory for game assets (USB-accessible external app files dir if mounted). */
    fun preferredAssetsDir(context: Context): File {
        val ext = context.getExternalFilesDir(null)
        return File(ext ?: context.filesDir, "assets").apply { mkdirs() }
    }

    /** Returns whichever assets dir actually contains default.xex or an .iso, else preferredAssetsDir. */
    fun activeAssetsDir(context: Context): File {
        val ext = context.getExternalFilesDir(null)?.let { File(it, "assets") }
        val internal = File(context.filesDir, "assets")
        fun hasGame(dir: File?): Boolean {
            if (dir == null || !dir.isDirectory) return false
            return dir.listFiles()?.any {
                val n = it.name.lowercase()
                it.isFile && (n == "default.xex" || n.endsWith(".iso"))
            } == true
        }
        return when {
            hasGame(ext) -> ext!!
            hasGame(internal) -> internal
            else -> preferredAssetsDir(context)
        }
    }

    /** Extracts precompiled SPIR-V shaders & recipes bundled in APK assets/share/ to filesDir/share/. */
    fun extractBundledShaders(context: Context): Int {
        val outDir = File(context.filesDir, "share").apply { mkdirs() }
        val names = try {
            context.assets.list("share") ?: emptyArray()
        } catch (_: Exception) {
            emptyArray()
        }
        var extracted = 0
        for (name in names) {
            val outFile = File(outDir, name)
            try {
                val assetSize = try {
                    context.assets.openFd("share/$name").use { it.length }
                } catch (_: Exception) {
                    -1L
                }
                if (assetSize > 0 && outFile.exists() && outFile.length() == assetSize) {
                    continue
                }
                context.assets.open("share/$name").use { input ->
                    val tmp = File(outDir, "$name.tmp")
                    FileOutputStream(tmp).use { output -> input.copyTo(output, 65536) }
                    if (outFile.exists()) outFile.delete()
                    tmp.renameTo(outFile)
                    extracted++
                }
            } catch (_: Exception) {
                // Non-fatal; runtime will fall back cleanly
            }
        }
        return extracted
    }

    /** Recursively copies a SAF document tree URI into preferredAssetsDir() so POSIX kernel/files.cpp can read it. */
    fun importTree(
        context: Context,
        treeUri: Uri,
        cancel: AtomicBoolean,
        onProgress: (Progress) -> Unit
    ): Result {
        val targetDir = preferredAssetsDir(context)
        val entries = mutableListOf<DocEntry>()
        val rootDocId = DocumentsContract.getTreeDocumentId(treeUri)
        collectEntries(context, treeUri, rootDocId, "", entries, cancel)

        val buf = ByteArray(128 * 1024)
        var copied = 0
        var skipped = 0
        var failed = 0
        var totalBytes = 0L

        for ((idx, entry) in entries.withIndex()) {
            if (cancel.get()) {
                return Result(copied, skipped, failed, totalBytes, targetDir, true)
            }
            val dst = File(targetDir, entry.relPath)
            dst.parentFile?.mkdirs()
            onProgress(Progress(idx, entries.size, entry.relPath, totalBytes, skipped))

            // Skip already-copied files with identical non-negative size (resumable import!)
            if (entry.size >= 0 && dst.exists() && dst.length() == entry.size) {
                skipped++
                continue
            }

            try {
                val tmp = File(dst.parentFile, "${dst.name}.part")
                context.contentResolver.openInputStream(entry.uri)?.use { input ->
                    FileOutputStream(tmp).use { output ->
                        while (!cancel.get()) {
                            val r = input.read(buf)
                            if (r <= 0) break
                            output.write(buf, 0, r)
                            totalBytes += r
                        }
                    }
                } ?: throw IllegalStateException("openInputStream returned null")

                if (cancel.get()) {
                    tmp.delete()
                    return Result(copied, skipped, failed, totalBytes, targetDir, true)
                }
                if (dst.exists()) dst.delete()
                if (!tmp.renameTo(dst)) throw IllegalStateException("rename failed")
                copied++
            } catch (_: Exception) {
                failed++
            }
        }
        onProgress(Progress(entries.size, entries.size, "", totalBytes, skipped))
        return Result(copied, skipped, failed, totalBytes, targetDir, false)
    }

    private fun collectEntries(
        context: Context,
        treeUri: Uri,
        parentDocId: String,
        prefix: String,
        out: MutableList<DocEntry>,
        cancel: AtomicBoolean
    ) {
        if (cancel.get()) return
        val childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId)
        val projection = arrayOf(
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
        )
        try {
            context.contentResolver.query(childrenUri, projection, null, null, null)?.use { c ->
                while (c.moveToNext() && !cancel.get()) {
                    val docId = c.getString(0) ?: continue
                    val name = c.getString(1) ?: continue
                    val mime = c.getString(2) ?: ""
                    val size = if (c.isNull(3)) -1L else c.getLong(3)
                    val rel = if (prefix.isEmpty()) name else "$prefix/$name"
                    if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                        collectEntries(context, treeUri, docId, rel, out, cancel)
                    } else {
                        val docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId)
                        out.add(DocEntry(docUri, rel, size))
                    }
                }
            }
        } catch (_: Exception) {
            // Skip unreadable directory node
        }
    }
}
