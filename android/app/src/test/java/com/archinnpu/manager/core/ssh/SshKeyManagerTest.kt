package com.archinnpu.manager.core.ssh

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.file.Files

class SshKeyManagerTest {
    @Test
    fun generatesAndPersistsValidOpenSshEd25519Key() {
        val dir = Files.createTempDirectory("archnpu_ssh_test").toFile()
        try {
            val mgr1 = SshKeyManager(dir)
            val pub1 = mgr1.getPublicKeyLine()
            assertTrue(pub1.startsWith("ssh-ed25519 "))
            assertTrue(pub1.endsWith(" archnpu@android"))

            val mgr2 = SshKeyManager(dir)
            val pub2 = mgr2.getPublicKeyLine()
            assertEquals(pub1, pub2)

            val cmd = SshKeyManager.buildSerialProvisionCommand(pub1)
            assertTrue(cmd.contains("/root/.ssh/authorized_keys"))
            assertTrue(cmd.contains(pub1))
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun guestProbeParsesMemDfLoadAndProcesses() {
        val sample = """
            MemTotal: 524288
            MemAvailable: 393216
            ---DF---
            /dev/vda 8.0G 2.4G 5.6G 30% /
            ---LOAD---
            0.42 0.35 0.21 1/64 312
            ---PS---
            sshd 1.2 0.8
            bash 0.3 0.4
        """.trimIndent()
        val parsed = GuestProbe.parseOutput(sample)
        assertTrue(parsed.sshReachable)
        assertEquals(512, parsed.memTotalMb)
        assertEquals(128, parsed.memUsedMb)
        assertEquals("2.4G", parsed.diskUsed)
        assertEquals("8.0G", parsed.diskTotal)
        assertEquals(30, parsed.diskPct)
        assertEquals("0.42 0.35 0.21", parsed.loadAvg)
        assertEquals(2, parsed.topProcs.size)
    }
}
