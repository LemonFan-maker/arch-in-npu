package com.archinnpu.manager

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.ui.components.AmbientMeshBackground
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import com.archinnpu.manager.ui.components.LocalGlassBackdrop
import com.archinnpu.manager.ui.theme.ArchNpuTheme
import com.archinnpu.manager.ui.theme.ThemeConfig
import com.kyant.backdrop.backdrops.layerBackdrop
import com.kyant.backdrop.backdrops.rememberLayerBackdrop

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            ArchNpuTheme(config = ThemeConfig()) {
                val backdrop = rememberLayerBackdrop()
                CompositionLocalProvider(LocalGlassBackdrop provides backdrop) {
                    Box(modifier = Modifier.fillMaxSize()) {
                        AmbientMeshBackground(modifier = Modifier.layerBackdrop(backdrop))
                        LiquidGlassSurface(
                            elevatedChrome = true,
                            modifier = Modifier.align(Alignment.Center)
                        ) {
                            Text(
                                text = "ArchNPU",
                                style = MaterialTheme.typography.headlineMedium,
                                color = MaterialTheme.colorScheme.onSurface,
                                modifier = Modifier.padding(horizontal = 28.dp, vertical = 18.dp)
                            )
                        }
                    }
                }
            }
        }
    }
}
