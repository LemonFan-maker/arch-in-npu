package com.archinnpu.manager.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import androidx.core.app.NotificationCompat
import com.archinnpu.manager.ArchNpuApp
import com.archinnpu.manager.MainActivity
import com.archinnpu.manager.core.model.VmState
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch

class VmForegroundService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var watchJob: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        ensureChannel()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val container = ArchNpuApp.of(this)
        if (intent?.action == ACTION_STOP_VM) {
            scope.launch {
                container.vmController.stopVmGraceful()
                stopSelf()
            }
            return START_NOT_STICKY
        }

        val initial = buildNotification("Starting ArchNPU...", "172.29.0.2")
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(NOTIF_ID, initial, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
        } else {
            startForeground(NOTIF_ID, initial)
        }

        watchJob?.cancel()
        watchJob = scope.launch {
            combine(
                container.vmController.state,
                container.vmController.latestTelemetry,
                container.vmController.thermal
            ) { st, tel, th -> Triple(st, tel, th) }.collect { (st, tel, th) ->
                if (st == VmState.STOPPED) {
                    stopForeground(STOP_FOREGROUND_REMOVE)
                    stopSelf()
                    return@collect
                }
                val title = "ArchNPU · ${st.label}"
                val mips = "%.2f".format(tel?.mipsInst ?: 0.0)
                val temp = if (th.apuC > 0f) " · ${"%.0f".format(th.apuC)}°C" else ""
                val text = "$mips MIPS$temp · 172.29.0.2"
                val nm = getSystemService(NotificationManager::class.java)
                nm.notify(NOTIF_ID, buildNotification(title, text))
            }
        }
        return START_STICKY
    }

    override fun onDestroy() {
        watchJob?.cancel()
        scope.cancel()
        super.onDestroy()
    }

    private fun ensureChannel() {
        val nm = getSystemService(NotificationManager::class.java)
        val ch = NotificationChannel(
            CHANNEL_ID,
            "ArchNPU VM Runtime",
            NotificationManager.IMPORTANCE_LOW
        )
        nm.createNotificationChannel(ch)
    }

    private fun buildNotification(title: String, text: String): Notification {
        val openIntent = PendingIntent.getActivity(
            this,
            0,
            Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        val stopIntent = PendingIntent.getService(
            this,
            1,
            Intent(this, VmForegroundService::class.java).setAction(ACTION_STOP_VM),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setContentTitle(title)
            .setContentText(text)
            .setOngoing(true)
            .setContentIntent(openIntent)
            .addAction(0, "Graceful Stop", stopIntent)
            .build()
    }

    companion object {
        private const val CHANNEL_ID = "archnpu_vm_runtime"
        private const val NOTIF_ID = 1090
        private const val ACTION_STOP_VM = "com.archinnpu.manager.ACTION_STOP_VM"

        fun start(context: Context) {
            val intent = Intent(context, VmForegroundService::class.java)
            context.startForegroundService(intent)
        }
    }
}
