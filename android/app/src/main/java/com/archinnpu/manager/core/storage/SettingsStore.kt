package com.archinnpu.manager.core.storage

import android.content.Context
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import com.archinnpu.manager.core.model.ActiveSession
import com.archinnpu.manager.core.model.BenchRecord
import com.archinnpu.manager.core.model.DiskImageEntry
import com.archinnpu.manager.core.model.PortForwardRule
import com.archinnpu.manager.core.model.SnippetItem
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.ui.theme.ThemeConfig
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map

private val Context.archDataStore by preferencesDataStore(name = "archnpu_prefs")

class SettingsStore(private val context: Context) {
    private object Keys {
        val THEME = stringPreferencesKey("theme_json")
        val VM_CONFIG = stringPreferencesKey("vm_config_json")
        val IMAGES = stringPreferencesKey("images_json")
        val FORWARDS = stringPreferencesKey("forwards_json")
        val SNIPPETS = stringPreferencesKey("snippets_json")
        val BENCH = stringPreferencesKey("bench_json")
        val SESSION = stringPreferencesKey("session_json")
        val ONBOARDING_DONE = booleanPreferencesKey("onboarding_done")
        val HUD_ENABLED = booleanPreferencesKey("hud_enabled")
        val SSH_PASSWORD = stringPreferencesKey("ssh_password")
    }

    val themeFlow: Flow<ThemeConfig> = context.archDataStore.data.map {
        ThemeConfig.fromJson(it[Keys.THEME])
    }

    val vmConfigFlow: Flow<VmConfig> = context.archDataStore.data.map {
        VmConfig.fromJson(it[Keys.VM_CONFIG])
    }

    val imagesFlow: Flow<List<DiskImageEntry>> = context.archDataStore.data.map {
        DiskImageEntry.listFromJson(it[Keys.IMAGES])
    }

    val forwardsFlow: Flow<List<PortForwardRule>> = context.archDataStore.data.map {
        PortForwardRule.listFromJson(it[Keys.FORWARDS])
    }

    val snippetsFlow: Flow<List<SnippetItem>> = context.archDataStore.data.map {
        SnippetItem.listFromJson(it[Keys.SNIPPETS])
    }

    val benchFlow: Flow<List<BenchRecord>> = context.archDataStore.data.map {
        BenchRecord.listFromJson(it[Keys.BENCH])
    }

    val onboardingDoneFlow: Flow<Boolean> = context.archDataStore.data.map {
        it[Keys.ONBOARDING_DONE] ?: false
    }

    val hudEnabledFlow: Flow<Boolean> = context.archDataStore.data.map {
        it[Keys.HUD_ENABLED] ?: false
    }

    val sshPasswordFlow: Flow<String> = context.archDataStore.data.map {
        it[Keys.SSH_PASSWORD] ?: "arch"
    }

    suspend fun saveTheme(config: ThemeConfig) {
        context.archDataStore.edit { it[Keys.THEME] = config.toJson() }
    }

    suspend fun saveVmConfig(config: VmConfig) {
        context.archDataStore.edit { it[Keys.VM_CONFIG] = config.toJson() }
    }

    suspend fun saveImages(images: List<DiskImageEntry>) {
        context.archDataStore.edit { it[Keys.IMAGES] = DiskImageEntry.listToJson(images) }
    }

    suspend fun saveForwards(rules: List<PortForwardRule>) {
        context.archDataStore.edit { it[Keys.FORWARDS] = PortForwardRule.listToJson(rules) }
    }

    suspend fun saveSnippets(snippets: List<SnippetItem>) {
        context.archDataStore.edit { it[Keys.SNIPPETS] = SnippetItem.listToJson(snippets) }
    }

    suspend fun appendBench(record: BenchRecord) {
        val current = benchFlow.first()
        val updated = (current + record).takeLast(24)
        context.archDataStore.edit { it[Keys.BENCH] = BenchRecord.listToJson(updated) }
    }

    suspend fun saveSession(session: ActiveSession?) {
        context.archDataStore.edit {
            if (session == null) it.remove(Keys.SESSION)
            else it[Keys.SESSION] = session.toJson()
        }
    }

    suspend fun loadSession(): ActiveSession? =
        ActiveSession.fromJson(context.archDataStore.data.first()[Keys.SESSION])

    suspend fun setOnboardingDone(done: Boolean) {
        context.archDataStore.edit { it[Keys.ONBOARDING_DONE] = done }
    }

    suspend fun setHudEnabled(enabled: Boolean) {
        context.archDataStore.edit { it[Keys.HUD_ENABLED] = enabled }
    }

    suspend fun saveSshPassword(password: String) {
        context.archDataStore.edit { it[Keys.SSH_PASSWORD] = password }
    }
}
