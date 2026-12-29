package com.archinnpu.manager.core.ssh

import net.i2p.crypto.eddsa.EdDSAPrivateKey
import net.i2p.crypto.eddsa.EdDSAPublicKey
import net.i2p.crypto.eddsa.KeyPairGenerator as Ed25519KeyPairGenerator
import net.i2p.crypto.eddsa.spec.EdDSANamedCurveTable
import net.i2p.crypto.eddsa.spec.EdDSAPrivateKeySpec
import net.i2p.crypto.eddsa.spec.EdDSAPublicKeySpec
import net.schmizz.sshj.userauth.keyprovider.KeyProvider
import net.schmizz.sshj.common.KeyType
import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.File
import java.security.KeyPair
import java.security.PrivateKey
import java.security.PublicKey
import java.util.Base64

class SshKeyManager(private val keyDir: File) {
    private val seedFile = File(keyDir, "id_ed25519.seed")
    private val pubFile = File(keyDir, "id_ed25519.pub")

    @Synchronized
    fun ensureKeyPair(): KeyPair {
        if (!keyDir.exists()) keyDir.mkdirs()
        val spec = EdDSANamedCurveTable.getByName(EdDSANamedCurveTable.ED_25519)
        if (seedFile.exists() && seedFile.length() == 32L) {
            val seed = seedFile.readBytes()
            val privSpec = EdDSAPrivateKeySpec(seed, spec)
            val pubSpec = EdDSAPublicKeySpec(privSpec.a, spec)
            val kp = KeyPair(EdDSAPublicKey(pubSpec), EdDSAPrivateKey(privSpec))
            if (!pubFile.exists()) {
                pubFile.writeText(formatOpenSshPublicKey(kp.public as EdDSAPublicKey) + "\n")
            }
            return kp
        }
        val gen = Ed25519KeyPairGenerator()
        gen.initialize(spec, java.security.SecureRandom())
        val kp = gen.generateKeyPair()
        val priv = kp.private as EdDSAPrivateKey
        seedFile.writeBytes(priv.seed)
        seedFile.setReadable(false, false)
        seedFile.setReadable(true, true)
        pubFile.writeText(formatOpenSshPublicKey(kp.public as EdDSAPublicKey) + "\n")
        return kp
    }

    fun getPublicKeyLine(): String {
        val kp = ensureKeyPair()
        return formatOpenSshPublicKey(kp.public as EdDSAPublicKey)
    }

    fun toSshjKeyProvider(): KeyProvider {
        val kp = ensureKeyPair()
        return object : KeyProvider {
            override fun getPrivate(): PrivateKey = kp.private
            override fun getPublic(): PublicKey = kp.public
            override fun getType(): KeyType = KeyType.ED25519
        }
    }

    companion object {
        fun formatOpenSshPublicKey(pub: EdDSAPublicKey, comment: String = "archnpu@android"): String {
            val baos = ByteArrayOutputStream()
            val dos = DataOutputStream(baos)
            val algo = "ssh-ed25519".toByteArray(Charsets.US_ASCII)
            val raw = pub.abyte
            dos.writeInt(algo.size)
            dos.write(algo)
            dos.writeInt(raw.size)
            dos.write(raw)
            dos.flush()
            val b64 = Base64.getEncoder().encodeToString(baos.toByteArray())
            return "ssh-ed25519 $b64 $comment"
        }

        fun buildSerialProvisionLines(pubKeyLine: String): List<String> {
            val escaped = pubKeyLine.replace("'", "'\"'\"'")
            return listOf(
                "mkdir -p /root/.ssh /run/sshd && chmod 700 /root/.ssh",
                "grep -qF '$escaped' /root/.ssh/authorized_keys 2>/dev/null || echo '$escaped' >> /root/.ssh/authorized_keys",
                "chmod 600 /root/.ssh/authorized_keys",
                "grep -q '^PermitRootLogin yes' /etc/ssh/sshd_config 2>/dev/null || (printf '\\nPermitRootLogin yes\\nPubkeyAuthentication yes\\n' >> /etc/ssh/sshd_config && pkill -HUP -x sshd 2>/dev/null || true)",
                "passwd -S root 2>/dev/null | grep -q ' L ' && usermod -p '*' root || true",
                "pgrep -x sshd >/dev/null 2>&1 || (ssh-keygen -A >/dev/null 2>&1; /usr/bin/sshd)",
                "sync"
            )
        }

        fun buildSerialProvisionCommand(pubKeyLine: String): String =
            "\n" + buildSerialProvisionLines(pubKeyLine).joinToString(" && ") + "\n"
    }
}
