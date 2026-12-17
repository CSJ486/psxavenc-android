package com.example.io

import android.content.ContentResolver
import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import com.example.model.MediaFileSelection
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Safely bridges Android Scoped Storage (SAF content:// URIs) to seekable POSIX file paths
 * required by FFmpeg avformat_open_input() and psxavenc VAG/VAGi fseek() header rewrites.
 */
object SafFileBridge {

    private const val WORK_DIR_NAME = "psxavenc_work"
    private const val BUFFER_SIZE = 64 * 1024

    fun querySelection(contentResolver: ContentResolver, uri: Uri): MediaFileSelection {
        var name = uri.lastPathSegment?.substringAfterLast('/') ?: "selected_file"
        var size: Long? = null

        contentResolver.query(
            uri,
            arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE),
            null,
            null,
            null,
        )?.use { cursor ->
            if (cursor.moveToFirst()) {
                val nameIdx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                val sizeIdx = cursor.getColumnIndex(OpenableColumns.SIZE)
                if (nameIdx >= 0 && !cursor.isNull(nameIdx)) {
                    name = cursor.getString(nameIdx)
                }
                if (sizeIdx >= 0 && !cursor.isNull(sizeIdx)) {
                    size = cursor.getLong(sizeIdx)
                }
            }
        }

        return MediaFileSelection(uri = uri, displayName = name, sizeBytes = size)
    }

    fun getWorkDir(context: Context): File {
        val dir = File(context.cacheDir, WORK_DIR_NAME)
        if (!dir.exists()) {
            dir.mkdirs()
        }
        return dir
    }

    fun createStagedOutputFile(context: Context, extension: String): File {
        val dir = getWorkDir(context)
        val safeExt = extension.filter { it.isLetterOrDigit() }.ifEmpty { "bin" }
        return File(dir, "out_${System.currentTimeMillis()}.$safeExt")
    }

    /**
     * Streams a SAF input URI into a seekable private cache file so FFmpeg can seek freely
     * (including MP4 containers with moov atoms at EOF) across all Android OEMs and API levels.
     */
    @Throws(IOException::class)
    fun stageInputUriToCache(
        context: Context,
        inputUri: Uri,
        displayName: String,
        cancelFlag: AtomicBoolean,
        onBytesCopied: (Long) -> Unit,
    ): File {
        val ext = displayName.substringAfterLast('.', "").filter { it.isLetterOrDigit() }.take(8)
        val suffix = if (ext.isNotEmpty()) ".$ext" else ".media"
        val destFile = File(getWorkDir(context), "in_${System.currentTimeMillis()}$suffix")

        val inputStream = context.contentResolver.openInputStream(inputUri)
            ?: throw IOException("Unable to open input URI: $inputUri")

        try {
            inputStream.use { input ->
                FileOutputStream(destFile).use { output ->
                    val buffer = ByteArray(BUFFER_SIZE)
                    var total = 0L
                    while (true) {
                        if (cancelFlag.get()) {
                            throw InterruptedIOException("Cancelled while staging input file")
                        }
                        val read = input.read(buffer)
                        if (read < 0) break
                        output.write(buffer, 0, read)
                        total += read
                        onBytesCopied(total)
                    }
                    output.flush()
                }
            }
            return destFile
        } catch (e: Exception) {
            destFile.delete()
            throw e
        }
    }

    /**
     * Copies the completed native output file cleanly back into the user-chosen SAF CreateDocument URI.
     */
    @Throws(IOException::class)
    fun copyOutputToSafUri(
        context: Context,
        sourceFile: File,
        outputUri: Uri,
        cancelFlag: AtomicBoolean,
    ): Long {
        if (!sourceFile.exists()) {
            throw IOException("Encoded output file does not exist: ${sourceFile.name}")
        }
        val outputStream = context.contentResolver.openOutputStream(outputUri, "wt")
            ?: throw IOException("Unable to open output destination URI: $outputUri")

        var totalWritten = 0L
        outputStream.use { out ->
            FileInputStream(sourceFile).use { input ->
                val buffer = ByteArray(BUFFER_SIZE)
                while (true) {
                    if (cancelFlag.get()) {
                        throw InterruptedIOException("Cancelled while writing output file")
                    }
                    val read = input.read(buffer)
                    if (read < 0) break
                    out.write(buffer, 0, read)
                    totalWritten += read
                }
                out.flush()
            }
        }
        return totalWritten
    }

    fun cleanupStagedFiles(vararg files: File?) {
        for (file in files) {
            try {
                if (file != null && file.exists()) {
                    file.delete()
                }
            } catch (_: Exception) {
                // Best-effort cleanup
            }
        }
    }

    fun cleanupAllCache(context: Context) {
        try {
            val dir = File(context.cacheDir, WORK_DIR_NAME)
            dir.listFiles()?.forEach { it.delete() }
        } catch (_: Exception) {
            // Best-effort cleanup
        }
    }

    class InterruptedIOException(message: String) : IOException(message)
}
