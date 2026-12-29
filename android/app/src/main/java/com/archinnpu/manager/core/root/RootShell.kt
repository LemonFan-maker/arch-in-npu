package com.archinnpu.manager.core.root

import com.topjohnwu.superuser.Shell
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

data class ShellExecResult(
    val code: Int,
    val out: List<String>,
    val err: List<String>
) {
    val isSuccess: Boolean get() = code == 0
    val stdoutText: String get() = out.joinToString("\n")
    val stderrText: String get() = err.joinToString("\n")
}

interface ShellExecutor {
    suspend fun isRootGranted(): Boolean
    suspend fun exec(vararg cmds: String): ShellExecResult
}

class LibSuShellExecutor : ShellExecutor {
    private val lock = Any()
    private var rootShell: Shell? = null

    private fun acquireRootShell(): Shell? {
        synchronized(lock) {
            val cur = rootShell
            if (cur != null && cur.isAlive && cur.isRoot) {
                return cur
            }
            if (cur != null) {
                try { cur.close() } catch (_: Throwable) {}
                rootShell = null
            }
            // bypass libsu global MainShell cache so newly granted SukiSU/KSU root takes effect immediately
            val fresh = try {
                Shell.Builder.create()
                    .setFlags(Shell.FLAG_MOUNT_MASTER)
                    .setTimeout(15)
                    .build()
            } catch (_: Throwable) {
                null
            }
            if (fresh != null && fresh.isRoot && fresh.isAlive) {
                rootShell = fresh
                return fresh
            }
            if (fresh != null) {
                try { fresh.close() } catch (_: Throwable) {}
            }
            return null
        }
    }

    override suspend fun isRootGranted(): Boolean = withContext(Dispatchers.IO) {
        acquireRootShell() != null
    }

    override suspend fun exec(vararg cmds: String): ShellExecResult = withContext(Dispatchers.IO) {
        val sh = acquireRootShell()
            ?: return@withContext ShellExecResult(-1, emptyList(), listOf("Root shell unavailable"))
        val res = sh.newJob().add(*cmds).exec()
        ShellExecResult(
            code = res.code,
            out = res.out,
            err = res.err
        )
    }
}

fun shellQuote(arg: String): String =
    "'" + arg.replace("'", "'\"'\"'") + "'"
