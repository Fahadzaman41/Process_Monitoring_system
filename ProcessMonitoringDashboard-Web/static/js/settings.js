/* =============================================================================
   settings.js - view + update application settings (GET/POST /api/settings)
   ========================================================================== */
(function () {
    'use strict';

    function itemHtml(k, v, mono) {
        return '<div class="info-item"><div class="k">' + k + '</div><div class="v' +
            (mono ? ' mono' : '') + '">' + PMD.escapeHtml(String(v)) + '</div></div>';
    }

    async function load() {
        try {
            const data = await PMD.api('/api/settings');
            const s = data.settings || {};
            document.getElementById('sample-interval').value = s.sample_interval_sec || '10';
            document.getElementById('history-enabled').checked =
                s.history_enabled === '1' || s.history_enabled === 'true';
            document.getElementById('refresh-ms').value = s.frontend_refresh_ms || '2000';
            document.getElementById('protected-list').value = s.protected_processes || '';

            const meta = data.meta || {};
            const el = document.getElementById('backend-info');
            el.innerHTML =
                itemHtml('Server version', meta.version || '-') +
                itemHtml('Server uptime', PMD.fmtNum(meta.server_uptime_seconds, 0) + ' s') +
                itemHtml('Database path', meta.database_path || '-', true) +
                itemHtml('History rows stored', PMD.fmtNum(meta.history_rows, 0)) +
                itemHtml('Live refresh interval', PMD.refreshIntervalMs() + ' ms');
            PMD.icons();
        } catch (err) {
            PMD.toast(err.message, 'error');
        }
    }

    async function save(e) {
        e.preventDefault();
        const btn = document.getElementById('save-btn');
        const status = document.getElementById('save-status');
        btn.disabled = true;
        try {
            const payload = {
                sample_interval_sec: parseInt(document.getElementById('sample-interval').value, 10),
                history_enabled: document.getElementById('history-enabled').checked,
                frontend_refresh_ms: parseInt(document.getElementById('refresh-ms').value, 10),
                protected_processes: document.getElementById('protected-list').value
            };
            const result = await PMD.api('/api/settings', { method: 'POST', body: payload });
            if (result.ok) {
                status.textContent = 'Saved ✓ (applied: ' + result.applied + ')';
                PMD.toast('Settings saved. ' + (result.applied || ''), 'success');
            } else {
                status.textContent = 'Some values rejected: ' + result.rejected;
                PMD.toast('Some values were rejected: ' + (result.rejected || ''), 'warning');
            }
            load();
            // refresh the cached settings so the new refresh interval is used after reload
            PMD.getSettings(true);
        } catch (err) {
            status.textContent = '';
            PMD.toast(err.message, 'error');
        } finally {
            btn.disabled = false;
        }
    }

    PMD.initPage({
        active: 'settings',
        title: 'Settings',
        subtitle: 'Sampling interval, history collection, refresh rate and termination protection',
        onReady: function () {
            load();
            document.getElementById('settings-form').addEventListener('submit', save);
            document.getElementById('test-btn').addEventListener('click', async function () {
                try {
                    const health = await PMD.api('/api/health');
                    PMD.toast('Backend is healthy — uptime ' + PMD.fmtNum(health.uptime_seconds, 0) +
                        ' s, ' + health.database.history_rows + ' history rows.', 'success');
                } catch (err) {
                    PMD.toast(err.message, 'error');
                }
            });
        }
    });
})();
