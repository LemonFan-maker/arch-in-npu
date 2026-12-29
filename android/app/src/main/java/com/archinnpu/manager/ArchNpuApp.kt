package com.archinnpu.manager

import android.app.Application
import com.topjohnwu.superuser.Shell
import org.bouncycastle.jce.provider.BouncyCastleProvider
import java.security.Security

class ArchNpuApp : Application() {
    override fun onCreate() {
        super.onCreate()
        Shell.setDefaultBuilder(
            Shell.Builder.create()
                .setFlags(Shell.FLAG_MOUNT_MASTER)
                .setTimeout(15)
        )
        // Android ships stripped BC; put full BC at end so Ed25519/SSHJ ciphers work
        if (Security.getProvider("BC") != null) {
            Security.removeProvider("BC")
        }
        Security.addProvider(BouncyCastleProvider())
    }
}
