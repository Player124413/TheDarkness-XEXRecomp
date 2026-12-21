package com.thedarkness.recomp

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.util.zip.ZipInputStream

data class GpuDriverInfo(
    val id: String,
    val name: String,
    val description: String,
    val author: String,
    val vendor: String,
    val driverVersion: String,
    val libraryName: String,
    val dirPath: String,
    val minApi: Int = 0
)

sealed class DriverImportResult {
    data class Success(val info: GpuDriverInfo) : DriverImportResult()
    data class Error(val message: String) : DriverImportResult()
}

object GpuDriverManager {
    private const val DRIVERS_DIR = "gpu_drivers"
    private const val META_FILE = "meta.json"

    // Must be inside internal filesDir (NOT sdcard) for Android Bionic dlopen / libadrenotools
    fun rootDir(context: Context): File = File(context.filesDir, DRIVERS_DIR).apply { mkdirs() }

    fun listDrivers(context: Context): List<GpuDriverInfo> {
        val root = rootDir(context)
        val dirs = root.listFiles()?.filter { it.isDirectory } ?: return emptyList()
        return dirs.mapNotNull { readDriverInfo(it) }.sortedBy { it.name.lowercase() }
    }

    fun getDriverById(context: Context, id: String): GpuDriverInfo? {
        if (id.isBlank()) return null
        val dir = File(rootDir(context), id)
        return if (dir.isDirectory) readDriverInfo(dir) else null
    }

    fun deleteDriver(context: Context, id: String): Boolean {
        if (id.isBlank()) return false
        val dir = File(rootDir(context), id)
        return if (dir.exists() && dir.parentFile?.canonicalPath == rootDir(context).canonicalPath) {
            dir.deleteRecursively()
        } else {
            false
        }
    }

    fun importZip(context: Context, uri: Uri): DriverImportResult {
        val displayName = queryDisplayName(context, uri) ?: "custom_driver.zip"
        val baseId = displayName.substringBeforeLast('.')
            .replace(Regex("[^A-Za-z0-9._-]"), "_")
            .take(48)
            .ifBlank { "driver" }
        val targetId = "${baseId}_${System.currentTimeMillis() % 100000}"
        val targetDir = File(rootDir(context), targetId)
        targetDir.mkdirs()

        try {
            val stream = context.contentResolver.openInputStream(uri)
                ?: return failAndClean(targetDir, "Не удалось открыть выбранный файл")

            var extractedCount = 0
            stream.use { input ->
                ZipInputStream(input.buffered()).use { zis ->
                    val targetCanonical = targetDir.canonicalPath + File.separator
                    val buf = ByteArray(64 * 1024)
                    while (true) {
                        val entry = zis.nextEntry ?: break
                        val name = entry.name.replace('\\', '/')
                        if (name.startsWith("/") || name.contains("../")) {
                            zis.closeEntry()
                            continue
                        }
                        val outFile = File(targetDir, name)
                        if (!outFile.canonicalPath.startsWith(targetCanonical)) {
                            zis.closeEntry()
                            continue
                        }
                        if (entry.isDirectory) {
                            outFile.mkdirs()
                        } else {
                            outFile.parentFile?.mkdirs()
                            FileOutputStream(outFile).use { fos ->
                                while (true) {
                                    val n = zis.read(buf)
                                    if (n <= 0) break
                                    fos.write(buf, 0, n)
                                }
                            }
                            outFile.setReadable(true, false)
                            if (name.endsWith(".so", ignoreCase = true)) {
                                outFile.setExecutable(true, false)
                            }
                            extractedCount++
                        }
                        zis.closeEntry()
                    }
                }
            }

            if (extractedCount == 0) {
                return failAndClean(targetDir, "Архив пустой или не является корректным .zip")
            }

            // Handle archives wrapped in a single top-level subfolder
            val topFiles = targetDir.listFiles() ?: emptyArray()
            if (topFiles.size == 1 && topFiles[0].isDirectory) {
                val sub = topFiles[0]
                sub.listFiles()?.forEach { child ->
                    child.renameTo(File(targetDir, child.name))
                }
                sub.deleteRecursively()
            }

            val info = readDriverInfo(targetDir)
                ?: return failAndClean(targetDir, "В архиве не найден драйвер Vulkan (.so / meta.json)")

            val libFile = File(targetDir, info.libraryName)
            if (!libFile.isFile) {
                return failAndClean(targetDir, "Библиотека '${info.libraryName}' не найдена в архиве")
            }
            if (!isArm64Elf(libFile)) {
                return failAndClean(targetDir, "Файл '${info.libraryName}' не является 64-битной библиотекой ARM64 (.so)")
            }

            return DriverImportResult.Success(info)
        } catch (e: Exception) {
            return failAndClean(targetDir, "Ошибка импорта: ${e.message ?: e.javaClass.simpleName}")
        }
    }

    private fun readDriverInfo(dir: File): GpuDriverInfo? {
        val metaFile = File(dir, META_FILE)
        var name = dir.name
        var description = ""
        var author = ""
        var vendor = "Custom"
        var driverVersion = ""
        var libName = ""
        var minApi = 0

        if (metaFile.isFile) {
            try {
                val obj = JSONObject(metaFile.readText())
                name = obj.optString("name", name).ifBlank { dir.name }
                description = obj.optString("description", "")
                author = obj.optString("author", "")
                vendor = obj.optString("vendor", vendor)
                driverVersion = obj.optString("driverVersion", obj.optString("packageVersion", ""))
                libName = obj.optString("libraryName", "")
                minApi = obj.optInt("minApi", 0)
            } catch (_: Exception) {
            }
        }

        if (libName.isBlank() || !File(dir, libName).isFile) {
            val so = dir.listFiles()?.firstOrNull {
                it.isFile && it.name.endsWith(".so", ignoreCase = true) &&
                    (it.name.contains("vulkan", ignoreCase = true) || it.name.contains("freedreno", ignoreCase = true))
            } ?: dir.listFiles()?.firstOrNull { it.isFile && it.name.endsWith(".so", ignoreCase = true) }
            if (so != null) libName = so.name
        }
        if (libName.isBlank()) return null

        return GpuDriverInfo(
            id = dir.name,
            name = name,
            description = description,
            author = author,
            vendor = vendor,
            driverVersion = driverVersion,
            libraryName = libName,
            dirPath = dir.absolutePath,
            minApi = minApi
        )
    }

    private fun isArm64Elf(file: File): Boolean {
        return try {
            val hdr = ByteArray(20)
            val read = file.inputStream().use { it.read(hdr) }
            if (read < 20) return false
            // ELF magic, ELFCLASS64 (2), EM_AARCH64 (183 = 0x00B7 little-endian)
            hdr[0] == 0x7F.toByte() &&
                hdr[1] == 'E'.code.toByte() &&
                hdr[2] == 'L'.code.toByte() &&
                hdr[3] == 'F'.code.toByte() &&
                hdr[4] == 2.toByte() &&
                hdr[18] == 0xB7.toByte() &&
                hdr[19] == 0x00.toByte()
        } catch (_: Exception) {
            false
        }
    }

    private fun queryDisplayName(context: Context, uri: Uri): String? {
        return try {
            context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                if (c.moveToFirst()) c.getString(0) else null
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun failAndClean(dir: File, message: String): DriverImportResult.Error {
        try {
            dir.deleteRecursively()
        } catch (_: Exception) {
        }
        return DriverImportResult.Error(message)
    }
}
