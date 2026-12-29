package com.archinnpu.manager

import android.Manifest
import android.content.pm.PackageManager
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.isImeVisible
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Dashboard
import androidx.compose.material.icons.rounded.FolderCopy
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material.icons.rounded.Terminal
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.archinnpu.manager.core.model.DiskImageEntry
import com.archinnpu.manager.core.model.PortForwardRule
import com.archinnpu.manager.core.model.SnippetItem
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.model.VmState
import com.archinnpu.manager.service.FloatingHudService
import com.archinnpu.manager.service.VmForegroundService
import com.archinnpu.manager.ui.components.AmbientMeshBackground
import com.archinnpu.manager.ui.components.LiquidGlassPill
import com.archinnpu.manager.ui.components.LocalGlassBackdrop
import com.archinnpu.manager.ui.components.RootLockShieldOverlay
import com.archinnpu.manager.ui.components.radialGrayscaleRing
import com.archinnpu.manager.ui.screens.DashboardScreen
import com.archinnpu.manager.ui.screens.FilesNpuScreen
import com.archinnpu.manager.ui.screens.OnboardingWizard
import com.archinnpu.manager.ui.screens.SettingsThemeScreen
import com.archinnpu.manager.ui.screens.SystemScreen
import com.archinnpu.manager.ui.screens.TerminalScreen
import com.archinnpu.manager.ui.theme.ArchNpuTheme
import com.archinnpu.manager.ui.theme.ThemeConfig
import com.kyant.backdrop.backdrops.layerBackdrop
import com.kyant.backdrop.backdrops.rememberLayerBackdrop
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

private data class NavTab(val label: String, val icon: ImageVector)

private const val THEME_TAB_INDEX = 4
private const val LOCK_RING_TARGET_FRAC = 0.82f

private val mainTabs = listOf(
    NavTab("Dash", Icons.Rounded.Dashboard),
    NavTab("Term", Icons.Rounded.Terminal),
    NavTab("Lab", Icons.Rounded.FolderCopy),
    NavTab("System", Icons.Rounded.Tune),
    NavTab("Theme", Icons.Rounded.Palette)
)

class MainActivity : ComponentActivity() {
    private val notifPermLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) !=
            PackageManager.PERMISSION_GRANTED
        ) {
            notifPermLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
        val container = ArchNpuApp.of(this)
        setContent {
            ArchNpuRoot(container = container, activity = this)
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ArchNpuRoot(container: AppContainer, activity: ComponentActivity) {
    val scope = rememberCoroutineScope()
    val lifecycleOwner = LocalLifecycleOwner.current

    val themeConfig by container.settings.themeFlow.collectAsState(initial = ThemeConfig())
    val vmConfig by container.settings.vmConfigFlow.collectAsState(initial = VmConfig())
    val images by container.settings.imagesFlow.collectAsState(initial = DiskImageEntry.defaults())
    val forwards by container.settings.forwardsFlow.collectAsState(initial = PortForwardRule.defaults())
    val snippets by container.settings.snippetsFlow.collectAsState(initial = SnippetItem.defaults())
    val benchHistory by container.settings.benchFlow.collectAsState(initial = emptyList())
    val hudEnabled by container.settings.hudEnabledFlow.collectAsState(initial = false)
    val sshPassword by container.settings.sshPasswordFlow.collectAsState(initial = "arch")

    val vmState by container.vmController.state.collectAsState()
    val activeSession by container.vmController.activeSession.collectAsState()
    val telemetry by container.vmController.latestTelemetry.collectAsState()
    val rootGranted by container.vmController.rootGranted.collectAsState()

    var selectedTab by remember { mutableIntStateOf(0) }
    var forceWizard by remember { mutableStateOf(false) }
    var startupRitualActive by remember { mutableStateOf(true) }
    var checkingRoot by remember { mutableStateOf(true) }
    var previewLockAnim by remember { mutableStateOf(false) }
    val ringRadius = remember { Animatable(0f) }

    // startup ritual: color -> expanding thin transparent ring -> check root -> auto contract if granted
    LaunchedEffect(Unit) {
        val rootCheck = async {
            val ok = container.vmController.refreshRootStatus()
            if (ok) container.vmController.reconnectIfRunning()
            ok
        }
        delay(160L)
        ringRadius.animateTo(
            targetValue = LOCK_RING_TARGET_FRAC,
            animationSpec = tween(durationMillis = 760, easing = FastOutSlowInEasing)
        )
        val granted = rootCheck.await()
        checkingRoot = false
        if (granted) {
            delay(180L)
            ringRadius.animateTo(
                targetValue = 0f,
                animationSpec = spring(dampingRatio = 0.78f, stiffness = 260f)
            )
        }
        startupRitualActive = false
    }

    // animate ring when root state changes or user enters/exits Theme tab
    LaunchedEffect(rootGranted, selectedTab, startupRitualActive, previewLockAnim) {
        if (startupRitualActive) return@LaunchedEffect
        val shouldLock = previewLockAnim || (!rootGranted && selectedTab != THEME_TAB_INDEX)
        if (shouldLock) {
            ringRadius.animateTo(
                targetValue = LOCK_RING_TARGET_FRAC,
                animationSpec = tween(durationMillis = 720, easing = FastOutSlowInEasing)
            )
        } else {
            ringRadius.animateTo(
                targetValue = 0f,
                animationSpec = spring(dampingRatio = 0.78f, stiffness = 260f)
            )
        }
    }

    // silent re-check when returning from KernelSU / Magisk manager
    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME && !startupRitualActive && !rootGranted) {
                scope.launch {
                    checkingRoot = true
                    val ok = container.vmController.refreshRootStatus()
                    if (ok) container.vmController.reconnectIfRunning()
                    checkingRoot = false
                }
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    LaunchedEffect(activeSession) {
        container.sshManager.attachSerial(activeSession)
    }

    LaunchedEffect(vmState) {
        if (vmState == VmState.RUNNING) {
            VmForegroundService.start(activity)
        }
    }

    val isLockedPage = (startupRitualActive || !rootGranted) && selectedTab != THEME_TAB_INDEX
    val ringVisible = ringRadius.value > 0.005f

    ArchNpuTheme(config = themeConfig) {
        // two acyclic backdrops: bgBackdrop for in-page cards, navBackdrop for floating overlays
        val bgBackdrop = rememberLayerBackdrop()
        val navBackdrop = rememberLayerBackdrop()

        Box(modifier = Modifier.fillMaxSize()) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .layerBackdrop(navBackdrop)
                    .radialGrayscaleRing(radiusFraction = ringRadius.value)
            ) {
                AmbientMeshBackground(modifier = Modifier.layerBackdrop(bgBackdrop))

                CompositionLocalProvider(LocalGlassBackdrop provides bgBackdrop) {
                    if (forceWizard) {
                        OnboardingWizard(
                            container = container,
                            vmConfig = vmConfig,
                            onFinish = {
                                forceWizard = false
                                scope.launch { container.settings.setOnboardingDone(true) }
                            }
                        )
                    } else {
                        val bottomPad = 92.dp
                        AnimatedContent(
                            targetState = selectedTab,
                            transitionSpec = { fadeIn() togetherWith fadeOut() },
                            label = "main_tab_switch"
                        ) { tab ->
                            when (tab) {
                                0 -> DashboardScreen(
                                    vmController = container.vmController,
                                    guestProbe = container.guestProbe,
                                    vmConfig = vmConfig,
                                    snippets = snippets,
                                    onStartVm = {
                                        VmForegroundService.start(activity)
                                        scope.launch { container.vmController.startVm(vmConfig) }
                                    },
                                    onStopVm = {
                                        scope.launch { container.vmController.stopVmGraceful() }
                                    },
                                    onForceStopVm = {
                                        scope.launch { container.vmController.forceStopVm() }
                                    },
                                    onSelectProfile = { profile ->
                                        scope.launch { container.vmController.applyProfile(profile) }
                                    },
                                    onRefreshNet = {
                                        scope.launch { container.vmController.refreshNetwork(forwards) }
                                    },
                                    onRunSnippet = { snippet ->
                                        container.sshManager.openSshTab(initialCmd = snippet.command)
                                        selectedTab = 1
                                    },
                                    bottomNavPadding = bottomPad
                                )
                                1 -> TerminalScreen(
                                    sshManager = container.sshManager,
                                    activeSession = activeSession,
                                    snippets = snippets,
                                    savedPassword = sshPassword,
                                    onSavePassword = { pwd ->
                                        scope.launch { container.settings.saveSshPassword(pwd) }
                                    },
                                    bottomNavPadding = bottomPad
                                )
                                2 -> FilesNpuScreen(
                                    sftp = container.sftp,
                                    sshManager = container.sshManager,
                                    telemetry = telemetry,
                                    benchHistory = benchHistory,
                                    onRecordBench = { rec ->
                                        scope.launch { container.settings.appendBench(rec) }
                                    },
                                    bottomNavPadding = bottomPad
                                )
                                3 -> SystemScreen(
                                    vmConfig = vmConfig,
                                    vmState = vmState,
                                    images = images,
                                    forwards = forwards,
                                    lanIp = remember(vmState) { container.network.detectLanIpv4() },
                                    imageManager = container.imageManager,
                                    onUpdateConfig = { cfg ->
                                        scope.launch { container.settings.saveVmConfig(cfg) }
                                    },
                                    onSaveImages = { list ->
                                        scope.launch { container.settings.saveImages(list) }
                                    },
                                    onSaveForwards = { list ->
                                        scope.launch {
                                            container.settings.saveForwards(list)
                                            if (vmState == VmState.RUNNING) {
                                                container.vmController.refreshNetwork(list)
                                            }
                                        }
                                    },
                                    bottomNavPadding = bottomPad
                                )
                                else -> SettingsThemeScreen(
                                    themeConfig = themeConfig,
                                    vmConfig = vmConfig,
                                    hudEnabled = hudEnabled,
                                    onUpdateTheme = { cfg ->
                                        scope.launch { container.settings.saveTheme(cfg) }
                                    },
                                    onUpdateVmConfig = { cfg ->
                                        scope.launch { container.settings.saveVmConfig(cfg) }
                                    },
                                    onToggleHud = { en ->
                                        scope.launch { container.settings.setHudEnabled(en) }
                                        if (en) FloatingHudService.start(activity) else FloatingHudService.stop(activity)
                                    },
                                    onShowWizard = { forceWizard = true },
                                    onReplayLockRing = {
                                        scope.launch {
                                            previewLockAnim = true
                                            delay(1100L)
                                            previewLockAnim = false
                                        }
                                    },
                                    bottomNavPadding = bottomPad
                                )
                            }
                        }
                    }
                }
            }

            CompositionLocalProvider(LocalGlassBackdrop provides navBackdrop) {
                RootLockShieldOverlay(
                    visible = isLockedPage && ringVisible && !forceWizard,
                    showActionCard = !startupRitualActive && !rootGranted && ringRadius.value >= LOCK_RING_TARGET_FRAC * 0.9f,
                    checking = checkingRoot,
                    onRequestRoot = {
                        scope.launch {
                            checkingRoot = true
                            val ok = container.vmController.refreshRootStatus()
                            if (ok) container.vmController.reconnectIfRunning()
                            checkingRoot = false
                        }
                    }
                )

                val imeOpen = WindowInsets.isImeVisible
                if (!forceWizard && !(selectedTab == 1 && imeOpen)) {
                    FloatingLiquidNavBar(
                        selectedIndex = selectedTab,
                        rootGranted = rootGranted,
                        onSelect = { idx ->
                            if (rootGranted || idx == THEME_TAB_INDEX || idx == 0) {
                                selectedTab = idx
                            }
                        },
                        modifier = Modifier
                            .align(Alignment.BottomCenter)
                            .navigationBarsPadding()
                            .padding(horizontal = 16.dp, vertical = 12.dp)
                    )
                }
            }
        }
    }
}

@Composable
private fun FloatingLiquidNavBar(
    selectedIndex: Int,
    rootGranted: Boolean,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier
) {
    val haptic = LocalHapticFeedback.current
    val scheme = MaterialTheme.colorScheme

    LiquidGlassPill(
        elevatedChrome = true,
        modifier = modifier.fillMaxWidth().height(64.dp)
    ) {
        BoxWithConstraints(
            modifier = Modifier.fillMaxSize().padding(5.dp)
        ) {
            val itemW = maxWidth / mainTabs.size
            val slideX by animateDpAsState(
                targetValue = itemW * selectedIndex,
                animationSpec = spring(dampingRatio = 0.76f, stiffness = 440f),
                label = "nav_pill_slide"
            )

            Box(
                modifier = Modifier
                    .offset(x = slideX)
                    .width(itemW)
                    .fillMaxHeight()
                    .clip(CircleShape)
                    .background(scheme.primaryContainer.copy(alpha = 0.85f))
            )

            Row(modifier = Modifier.fillMaxSize()) {
                mainTabs.forEachIndexed { idx, item ->
                    val sel = idx == selectedIndex
                    val lockedTab = !rootGranted && idx != THEME_TAB_INDEX
                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.Center,
                        modifier = Modifier
                            .weight(1f)
                            .fillMaxHeight()
                            .clip(CircleShape)
                            .alpha(if (lockedTab && !sel) 0.55f else 1f)
                            .clickable(
                                interactionSource = remember { MutableInteractionSource() },
                                indication = null
                            ) {
                                if (!sel) {
                                    haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    onSelect(idx)
                                }
                            }
                    ) {
                        Icon(
                            imageVector = item.icon,
                            contentDescription = item.label,
                            tint = if (sel) scheme.onPrimaryContainer else scheme.onSurfaceVariant,
                            modifier = Modifier.size(21.dp)
                        )
                        Text(
                            text = item.label,
                            style = MaterialTheme.typography.labelSmall,
                            color = if (sel) scheme.onPrimaryContainer else scheme.onSurfaceVariant
                        )
                    }
                }
            }
        }
    }
}
