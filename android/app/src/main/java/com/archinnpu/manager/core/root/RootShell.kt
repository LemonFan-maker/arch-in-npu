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
    override suspend fun isRootGranted(): Boolean = withContext(Dispatchers.IO) {
        runCatching { Shell.getShell().isRoot }.getOrDefault(false)
    }

    override suspend fun exec(vararg cmds: String): ShellExecResult = withContext(Dispatchers.IO) {
        val res = Shell.cmd(*cmds).exec()
        ShellExecResult(
            code = res.code,
            out = res.out,
            err = res.err
        )
    }
}

fun shellQuote(arg: String): String =
    "'" + arg.replace("'", "'\"'\"'") + "'"
