package com.archinnpu.manager.service

import android.service.quicksettings.Tile
import android.service.quicksettings.TileService
import com.archinnpu.manager.ArchNpuApp
import com.archinnpu.manager.core.model.VmState
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

class VmQuickTileService : TileService() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)

    override fun onStartListening() {
        super.onStartListening()
        refreshTile()
    }

    override fun onClick() {
        super.onClick()
        val container = ArchNpuApp.of(this)
        scope.launch {
            val st = container.vmController.state.value
            if (st == VmState.RUNNING) {
                container.vmController.stopVmGraceful()
            } else if (st == VmState.STOPPED || st == VmState.ERROR) {
                val cfg = container.settings.vmConfigFlow.first()
                VmForegroundService.start(this@VmQuickTileService)
                container.vmController.startVm(cfg)
            }
            refreshTile()
        }
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    private fun refreshTile() {
        val tile = qsTile ?: return
        val container = ArchNpuApp.of(this)
        val st = container.vmController.state.value
        val mips = container.vmController.latestTelemetry.value?.mipsInst ?: 0.0
        tile.label = "ArchNPU"
        tile.subtitle = when (st) {
            VmState.RUNNING -> "${"%.1f".format(mips)} MIPS"
            else -> st.label
        }
        tile.state = when (st) {
            VmState.RUNNING, VmState.STARTING -> Tile.STATE_ACTIVE
            else -> Tile.STATE_INACTIVE
        }
        tile.updateTile()
    }
}
