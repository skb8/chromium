// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

package org.chromium.chrome.browser.tracing.settings;

import android.content.Context;
import android.os.Bundle;
import android.text.InputType;

import androidx.preference.EditTextPreference;
import androidx.preference.Preference;

import org.chromium.base.Callback;
import org.chromium.base.ResettersForTesting;
import org.chromium.base.TriState;
import org.chromium.base.TriStateUtils;
import org.chromium.base.supplier.MonotonicObservableSupplier;
import org.chromium.base.supplier.NonNullObservableSupplier;
import org.chromium.base.supplier.ObservableSuppliers;
import org.chromium.base.version_info.Channel;
import org.chromium.base.version_info.VersionConstants;
import org.chromium.base.version_info.VersionInfo;
import org.chromium.build.annotations.NullMarked;
import org.chromium.build.annotations.Nullable;
import org.chromium.chrome.R;
import org.chromium.chrome.browser.DevToolsServer;
import org.chromium.chrome.browser.DevToolsServer.LoopbackStatus;
import org.chromium.chrome.browser.preferences.ChromePreferenceKeys;
import org.chromium.chrome.browser.preferences.ChromeSharedPreferences;
import org.chromium.chrome.browser.preferences.Pref;
import org.chromium.chrome.browser.prefs.LocalStatePrefs;
import org.chromium.chrome.browser.settings.ChromeBaseSettingsFragment;
import org.chromium.chrome.browser.settings.search.ChromeBaseSearchIndexProvider;
import org.chromium.components.browser_ui.settings.ChromeSwitchPreference;
import org.chromium.components.browser_ui.settings.EmbeddableSettingsPage;
import org.chromium.components.browser_ui.settings.SettingsUtils;
import org.chromium.components.browser_ui.settings.search.SettingsIndexData;
import org.chromium.components.prefs.PrefChangeRegistrar;
import org.chromium.components.prefs.PrefService;
import org.chromium.ui.base.Clipboard;
import org.chromium.ui.widget.Toast;

import java.util.Objects;
import java.util.UUID;

/** Settings fragment containing preferences aimed at Chrome and web developers. */
@NullMarked
public class DeveloperSettings extends ChromeBaseSettingsFragment
        implements EmbeddableSettingsPage {
    private static final String UI_PREF_BETA_STABLE_HINT = "beta_stable_hint";
    private static final String PREF_LOCAL_CDP_ENABLED = "local_cdp_enabled";
    private static final String PREF_LOCAL_CDP_PORT = "local_cdp_port";
    private static final String PREF_LOCAL_CDP_REQUIRE_TOKEN = "local_cdp_require_token";
    private static final String PREF_LOCAL_CDP_COPY_TOKEN = "local_cdp_copy_token";
    private final Callback<Integer> mLoopbackStatusObserver = status -> updateLoopbackPreferences();
    private @Nullable PrefChangeRegistrar mLoopbackPrefRegistrar;

    // Non-translated strings:
    private static final String MSG_DEVELOPER_OPTIONS_TITLE = "Developer options";
    private final NonNullObservableSupplier<String> mPageTitle =
            ObservableSuppliers.createNonNull(MSG_DEVELOPER_OPTIONS_TITLE);

    private static @TriState int sIsEnabledForTests;

    public static boolean shouldShowDeveloperSettings() {
        // Always enabled on canary, dev and local builds, otherwise can be enabled by tapping the
        // Chrome version in Settings>About multiple times.
        if (sIsEnabledForTests != TriState.NOT_SET) return sIsEnabledForTests == TriState.TRUE;

        if (VersionConstants.CHANNEL <= Channel.DEV) return true;
        return ChromeSharedPreferences.getInstance()
                .readBoolean(ChromePreferenceKeys.SETTINGS_DEVELOPER_ENABLED, false);
    }

    public static void setDeveloperSettingsEnabled() {
        ChromeSharedPreferences.getInstance()
                .writeBoolean(ChromePreferenceKeys.SETTINGS_DEVELOPER_ENABLED, true);
    }

    public static void setIsEnabledForTests(boolean isEnabled) {
        sIsEnabledForTests = TriStateUtils.from(isEnabled);
        ResettersForTesting.register(() -> sIsEnabledForTests = TriState.NOT_SET);
    }

    @Override
    public void onCreatePreferences(@Nullable Bundle savedInstanceState, @Nullable String s) {
        SettingsUtils.addPreferencesFromResource(this, R.xml.developer_preferences);

        if (shouldRemoveBetaStableHint()) {
            getPreferenceScreen().removePreference(findPreference(UI_PREF_BETA_STABLE_HINT));
        }
        configureLoopbackPreferences();
    }

    @Override
    public void onStart() {
        super.onStart();
        mLoopbackPrefRegistrar = new PrefChangeRegistrar(LocalStatePrefs.get());
        mLoopbackPrefRegistrar.addObserver(
                Pref.DEV_TOOLS_REMOTE_DEBUGGING_ALLOWED, this::updateLoopbackPreferences);
        DevToolsServer.getLoopbackStatus().addSyncObserverAndPostIfNonNull(mLoopbackStatusObserver);
        updateLoopbackPreferences();
    }

    @Override
    public void onStop() {
        DevToolsServer.getLoopbackStatus().removeObserver(mLoopbackStatusObserver);
        if (mLoopbackPrefRegistrar != null) {
            mLoopbackPrefRegistrar.destroy();
            mLoopbackPrefRegistrar = null;
        }
        super.onStop();
    }

    private void configureLoopbackPreferences() {
        PrefService localState = LocalStatePrefs.get();
        Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_ENABLED))
                .setOnPreferenceChangeListener(
                        (preference, value) -> {
                            localState.setBoolean(Pref.DEV_TOOLS_LOOPBACK_ENABLED, (boolean) value);
                            updateLoopbackPreferences();
                            return true;
                        });
        EditTextPreference port = Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_PORT));
        port.setOnBindEditTextListener(
                editText -> editText.setInputType(InputType.TYPE_CLASS_NUMBER));
        port.setOnPreferenceChangeListener(
                (preference, value) -> {
                    int number;
                    try {
                        number = Integer.parseInt((String) value);
                    } catch (NumberFormatException e) {
                        number = 0;
                    }
                    if (number < 1024 || number > 65535) {
                        Toast.makeText(
                                        requireContext(),
                                        "Choose a port from 1024 to 65535.",
                                        Toast.LENGTH_SHORT)
                                .show();
                        return false;
                    }
                    localState.setInteger(Pref.DEV_TOOLS_LOOPBACK_PORT, number);
                    updateLoopbackPreferences();
                    return false;
                });
        Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_REQUIRE_TOKEN))
                .setOnPreferenceChangeListener(
                        (preference, value) -> {
                            String token = (boolean) value ? UUID.randomUUID().toString() : "";
                            localState.setString(Pref.DEV_TOOLS_LOOPBACK_TOKEN, token);
                            updateLoopbackPreferences();
                            return true;
                        });
        Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_COPY_TOKEN))
                .setOnPreferenceClickListener(
                        preference -> {
                            Clipboard.getInstance()
                                    .setPassword(
                                            localState.getString(Pref.DEV_TOOLS_LOOPBACK_TOKEN));
                            return true;
                        });
    }

    private void updateLoopbackPreferences() {
        PrefService localState = LocalStatePrefs.get();
        boolean allowed = localState.getBoolean(Pref.DEV_TOOLS_REMOTE_DEBUGGING_ALLOWED);
        boolean enabled = localState.getBoolean(Pref.DEV_TOOLS_LOOPBACK_ENABLED);
        boolean requireToken = !localState.getString(Pref.DEV_TOOLS_LOOPBACK_TOKEN).isEmpty();
        int port = localState.getInteger(Pref.DEV_TOOLS_LOOPBACK_PORT);

        ChromeSwitchPreference server =
                Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_ENABLED));
        server.setEnabled(allowed);
        server.setChecked(enabled);
        String endpoint = "127.0.0.1:" + port;
        if (!allowed) {
            server.setSummary("Disabled by your administrator.");
        } else if (!enabled) {
            server.setSummary("Allow debugging from apps on this device at " + endpoint + ".");
        } else {
            server.setSummary(
                    switch (DevToolsServer.getLoopbackStatus().get()) {
                        case LoopbackStatus.LISTENING -> "Listening on " + endpoint;
                        case LoopbackStatus.BIND_FAILED ->
                                "Could not open " + endpoint + ". Choose another port or retry.";
                        default -> "Starting on " + endpoint + "…";
                    });
        }

        EditTextPreference portPreference =
                Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_PORT));
        portPreference.setEnabled(allowed);
        portPreference.setText(Integer.toString(port));
        portPreference.setSummary(Integer.toString(port));
        ChromeSwitchPreference requireTokenPreference =
                Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_REQUIRE_TOKEN));
        requireTokenPreference.setEnabled(allowed);
        requireTokenPreference.setChecked(requireToken);
        Preference copyToken = Objects.requireNonNull(findPreference(PREF_LOCAL_CDP_COPY_TOKEN));
        copyToken.setEnabled(allowed && requireToken);
    }

    private static boolean shouldRemoveBetaStableHint() {
        return VersionInfo.isBetaBuild() || VersionInfo.isStableBuild();
    }

    @Override
    public MonotonicObservableSupplier<String> getPageTitle() {
        return mPageTitle;
    }

    @Override
    public @AnimationType int getAnimationType() {
        return AnimationType.PROPERTY;
    }

    @Override
    public @Nullable String getMainMenuKey() {
        return "developer";
    }

    public static final ChromeBaseSearchIndexProvider SEARCH_INDEX_DATA_PROVIDER =
            new ChromeBaseSearchIndexProvider(
                    DeveloperSettings.class.getName(), R.xml.developer_preferences) {

                @Override
                public void updateDynamicPreferences(Context context, SettingsIndexData indexData) {
                    if (DeveloperSettings.shouldRemoveBetaStableHint()) {
                        indexData.removeEntry(getUniqueId(UI_PREF_BETA_STABLE_HINT));
                    }
                }
            };
}
