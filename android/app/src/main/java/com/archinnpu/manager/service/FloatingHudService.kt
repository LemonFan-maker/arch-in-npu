package com.archinnpu.manager.service

import android.app.Service
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.drawable.GradientDrawable
import android.os.IBinder
import android.provider.Settings
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.WindowManager
import android.widget.TextView
import com.archinnpu.manager.ArchNpuApp
import com.archinnpu.manager.MainActivity
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import kotlin.math.abs

class FloatingHudService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var wm: WindowManager? = null
    private var pillView: TextView? = null
    private var watchJob: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (!Settings.canDrawOverlays(this)) {
            stopSelf()
            return START_NOT_STICKY
        }
        if (pillView == null) {
            attachOverlay()
        }
        return START_STICKY
    }

    private fun attachOverlay() {
        val windowManager = getSystemService(WINDOW_SERVICE) as WindowManager
        wm = windowManager
        val dm = resources.displayMetrics
        val padH = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 12f, dm).toInt()
        val padV = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 7f, dm).toInt()
        val radius = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 20f, dm)

        val bg = GradientDrawable().apply {
            shape = GradientDrawable.RECTANGLE
            cornerRadius = radius
            setColor(Color.argb(196, 16, 22, 34))
            setStroke(
                TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 1f, dm).toInt(),
                Color.argb(90, 255, 255, 255)
            )
        }

        val tv = TextView(this).apply {
            text = "ArchNPU · 0.0 MIPS"
            setTextColor(Color.WHITE)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            background = bg
            setPadding(padH, padV, padH, padV)
            fontFeatureSettings = "tnum"
        }

        val params = WindowManager.LayoutParams(
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.TOP or Gravity.START
            x = 24
            y = 180
        }

        var startX = 0
        var startY = 0
        var downRawX = 0f
        var downRawY = 0f
        tv.setOnTouchListener { _, ev ->
            when (ev.action) {
                MotionEvent.ACTION_DOWN -> {
                    startX = params.x
                    startY = params.y
                    downRawX = ev.rawX
                    downRawY = ev.rawY
                    true
                }
                MotionEvent.ACTION_MOVE -> {
                    params.x = startX + (ev.rawX - downRawX).toInt()
                    params.y = startY + (ev.rawY - downRawY).toInt()
                    windowManager.updateViewLayout(tv, params)
                    true
                }
                MotionEvent.ACTION_UP -> {
                    val dx = abs(ev.rawX - downRawX)
                    val dy = abs(ev.rawY - downRawY)
                    if (dx < 12f && dy < 12f) {
                        val open = Intent(this, MainActivity::class.java)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP)
                        startActivity(open)
                    } else {
                        val snapRight = params.x > dm.widthPixels / 2
                        params.x = if (snapRight) (dm.widthPixels - tv.width - 18).coerceAtLeast(18) else 18
                        windowManager.updateViewLayout(tv, params)
                    }
                    true
                }
                else -> false
            }
        }

        windowManager.addView(tv, params)
        pillView = tv

        val container = ArchNpuApp.of(this)
        watchJob?.cancel()
        watchJob = scope.launch {
            combine(
                container.vmController.latestTelemetry,
                container.vmController.thermal,
                container.vmController.state
            ) { tel, th, st -> Triple(tel, th, st) }.collect { (tel, th, st) ->
                val mips = "%.1f".format(tel?.mipsInst ?: 0.0)
                val c = tel?.cores ?: 0
                val coreStr = when (c and 3) {
                    3 -> "C0+C1"
                    2 -> "C1"
                    1 -> "C0"
                    else -> st.label
                }
                val tempStr = if (th.apuC > 0f) " · ${"%.0f".format(th.apuC)}°C" else ""
                tv.text = "$mips MIPS · $coreStr$tempStr"
            }
        }
    }

    override fun onDestroy() {
        watchJob?.cancel()
        pillView?.let {
            try {
                wm?.removeView(it)
            } catch (_: Throwable) {
            }
        }
        pillView = null
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        fun start(context: Context) {
            context.startService(Intent(context, FloatingHudService::class.java))
        }

        fun stop(context: Context) {
            context.stopService(Intent(context, FloatingHudService::class.java))
        }
    }
}
