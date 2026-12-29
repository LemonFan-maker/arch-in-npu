package com.archinnpu.manager.core.ssh

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import net.schmizz.sshj.sftp.FileMode
import net.schmizz.sshj.sftp.OpenMode
import net.schmizz.sshj.sftp.SFTPClient
import java.io.InputStream
import java.io.OutputStream
import java.util.EnumSet

data class RemoteEntry(
    val name: String,
    val path: String,
    val isDirectory: Boolean,
    val sizeBytes: Long,
    val mtimeSec: Long
)

class SftpRepository(private val ssh: SshSessionManager) {
    private suspend fun <T> withSftp(block: (SFTPClient) -> T): Result<T> = withContext(Dispatchers.IO) {
        runCatching {
            ssh.openAuthenticatedClient().use { client ->
                client.newSFTPClient().use { sftp -> block(sftp) }
            }
        }
    }

    suspend fun listDir(path: String): Result<List<RemoteEntry>> = withSftp { sftp ->
        val norm = if (path.isBlank()) "/" else path
        sftp.ls(norm)
            .filter { it.name != "." && it.name != ".." }
            .map { info ->
                RemoteEntry(
                    name = info.name,
                    path = info.path,
                    isDirectory = info.attributes.type == FileMode.Type.DIRECTORY,
                    sizeBytes = info.attributes.size,
                    mtimeSec = info.attributes.mtime
                )
            }
            .sortedWith(compareByDescending<RemoteEntry> { it.isDirectory }.thenBy { it.name.lowercase() })
    }

    suspend fun mkdir(path: String): Result<Unit> = withSftp { sftp ->
        sftp.mkdirs(path)
    }

    suspend fun delete(path: String, isDir: Boolean): Result<Unit> = withSftp { sftp ->
        if (isDir) sftp.rmdir(path) else sftp.rm(path)
    }

    suspend fun rename(oldPath: String, newPath: String): Result<Unit> = withSftp { sftp ->
        sftp.rename(oldPath, newPath)
    }

    suspend fun readText(path: String, maxBytes: Int = 256 * 1024): Result<String> = withSftp { sftp ->
        sftp.open(path, EnumSet.of(OpenMode.READ)).use { rf ->
            val buf = ByteArray(maxBytes)
            val n = rf.read(0L, buf, 0, buf.size)
            if (n <= 0) "" else String(buf, 0, n, Charsets.UTF_8)
        }
    }

    suspend fun writeText(path: String, content: String): Result<Unit> = withSftp { sftp ->
        val data = content.toByteArray(Charsets.UTF_8)
        sftp.open(path, EnumSet.of(OpenMode.WRITE, OpenMode.CREAT, OpenMode.TRUNC)).use { rf ->
            rf.write(0L, data, 0, data.size)
        }
    }

    suspend fun upload(input: InputStream, remotePath: String): Result<Long> = withSftp { sftp ->
        sftp.open(remotePath, EnumSet.of(OpenMode.WRITE, OpenMode.CREAT, OpenMode.TRUNC)).use { rf ->
            val buf = ByteArray(32768)
            var offset = 0L
            while (true) {
                val n = input.read(buf)
                if (n <= 0) break
                rf.write(offset, buf, 0, n)
                offset += n
            }
            offset
        }
    }

    suspend fun download(remotePath: String, output: OutputStream): Result<Long> = withSftp { sftp ->
        sftp.open(remotePath, EnumSet.of(OpenMode.READ)).use { rf ->
            val buf = ByteArray(32768)
            var offset = 0L
            while (true) {
                val n = rf.read(offset, buf, 0, buf.size)
                if (n <= 0) break
                output.write(buf, 0, n)
                offset += n
            }
            output.flush()
            offset
        }
    }
}
