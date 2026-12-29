package com.archinnpu.manager

import android.app.Application
import com.topjohnwu.superuser.Shell
import org.bouncycastle.jce.provider.BouncyCastleProvider
import java.security.Security

class ArchNpuApp : Application() {
    lateinit var container: AppContainer
        private set

    override fun onCreate() {
        super.onCreate()
        Shell.setDefaultBuilder(
            Shell.Builder.create()
                .setFlags(Shell.FLAG_MOUNT_MASTER)
                .setTimeout(15)
        )
        if (Security.getProvider("BC") != null) {
            Security.removeProvider("BC")
        }
        Security.addProvider(BouncyCastleProvider())
        container = AppContainer(this)
    }

    companion object {
        fun of(context: android.content.Context): AppContainer =
            (context.applicationContext as ArchNpuApp).container
    }
}
