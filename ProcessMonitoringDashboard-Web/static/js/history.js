/* =============================================================================
   history.js - SQLite-backed monitoring history: date/time filtering,
   historical chart, snapshot table, CSV export and safe deletion.
   ========================================================================== */
(function () {
    'use strict';

    let historyChart = null;
    let range = { from: 0, to: 0 };  // epoch seconds; 0 = unbounded

    function timeLabel(epochSec) {
        const d = new Date(epochSec * 1000);
        const pad = function (n) { return String(n).padStart(2, '0'); };
        return pad(d.getMonth() + 1) + '/' + pad(d.getDate()) + ' ' +
            pad(d.getHours()) + ':' + pad(d.getMinutes());
    }

    function buildChart() {
        const grid = PMD.gridOptions();
        historyChart = new Chart(document.getElementById('historyChart'), {
            type: 'line',
            data: {
                labels: [],
                datasets: [
                    { label: 'CPU %', data: [], borderColor: PMD.colors.primary,
                        backgroundColor: PMD.colors.primaryFill, fill: true, tension: 0.3,
                        pointRadius: 0, borderWidth: 2 },
                    { label: 'RAM %', data: [], borderColor: PMD.colors.success,
                        backgroundColor: PMD.colors.successFill, fill: true, tension: 0.3,
                        pointRadius: 0, borderWidth: 2 },
                    { label: 'Running procs', data: [], borderColor: PMD.colors.warning,
                        backgroundColor: 'transparent', tension: 0.3, pointRadius: 0,
                        borderWidth: 1.5, yAxisID: 'y2' }
                ]
            },
            options: {
                maintainAspectRatio: false, responsive: true,
                interaction: { mode: 'index', intersect: false },
                scales: {
                    x: grid,
                    y: Object.assign({ min: 0, max: 100, position: 'left' }, grid),
                    y2: Object.assign({ min: 0, position: 'right', grid: { drawOnChartArea: false } }, grid)
                }
            }
        });
    }

    function presetRange(minutes) {
        const to = Math.floor(Date.now() / 1000);
        if (!minutes) return { from: 0, to: 0 };
        return { from: to - minutes * 60, to: 0 };
    }

    function syncInputs() {
        const fromEl = document.getElementById('from-input');
        const toEl = document.getElementById('to-input');
        if (range.from > 0) {
            fromEl.value = PMD.toLocalInputValue(new Date(range.from * 1000));
        }
        if (range.to > 0) {
            toEl.value = PMD.toLocalInputValue(new Date(range.to * 1000));
        } else {
            toEl.value = PMD.toLocalInputValue(new Date());
        }
    }

    async function load() {
        const params = new URLSearchParams();
        if (range.from > 0) params.set('from', range.from);
        if (range.to > 0) params.set('to', range.to);
        params.set('limit', 5000);
        try {
            const data = await PMD.api('/api/history?' + params.toString());
            const rows = data.rows || [];

            document.getElementById('stat-count').textContent = PMD.fmtNum(data.stats.count, 0);
            document.getElementById('stat-avg-cpu').textContent = PMD.fmtPct(data.stats.avg_cpu);
            document.getElementById('stat-max-cpu').textContent = PMD.fmtPct(data.stats.max_cpu);
            document.getElementById('stat-avg-mem').textContent = PMD.fmtPct(data.stats.avg_mem);

            historyChart.data.labels = rows.map(function (r) { return timeLabel(r.t); });
            historyChart.data.datasets[0].data = rows.map(function (r) { return r.cpu; });
            historyChart.data.datasets[1].data = rows.map(function (r) { return r.mem; });
            historyChart.data.datasets[2].data = rows.map(function (r) { return r.running; });
            historyChart.update('none');

            const shown = rows.slice().reverse().slice(0, 300);
            let html = '<table class="data-table"><thead><tr>' +
                '<th>Timestamp</th><th>Datetime</th><th>CPU %</th><th>RAM %</th>' +
                '<th>Total Procs</th><th>Running</th><th>Sleeping</th>' +
                '</tr></thead><tbody>';
            if (shown.length === 0) {
                html += '<tr><td colspan="7"><div class="loading-block" style="padding:24px">' +
                    'No history stored yet for this range. Samples are written every ' +
                    'sample_interval_sec (Settings page).</div></td></tr>';
            }
            shown.forEach(function (r) {
                html += '<tr>' +
                    '<td class="mono">' + r.t + '</td>' +
                    '<td>' + PMD.fmtTimestamp(r.t) + '</td>' +
                    '<td>' + PMD.fmtPct(r.cpu) + '</td>' +
                    '<td>' + PMD.fmtPct(r.mem) + '</td>' +
                    '<td>' + r.total + '</td>' +
                    '<td>' + r.running + '</td>' +
                    '<td>' + r.sleeping + '</td></tr>';
            });
            html += '</tbody></table>';
            document.getElementById('history-table').innerHTML = html;

            // update the CSV export link to the same range
            document.getElementById('export-btn').href =
                '/api/history/export?' + params.toString();
        } catch (err) {
            PMD.toast(err.message, 'error');
        }
    }

    function bindEvents() {
        document.querySelectorAll('.preset').forEach(function (btn) {
            btn.addEventListener('click', function () {
                document.querySelectorAll('.preset').forEach(function (b) { b.classList.remove('active'); });
                btn.classList.add('active');
                range = presetRange(parseInt(btn.getAttribute('data-minutes'), 10));
                syncInputs();
                load();
            });
        });
        document.getElementById('apply-btn').addEventListener('click', function () {
            const fromVal = document.getElementById('from-input').value;
            const toVal = document.getElementById('to-input').value;
            range.from = fromVal ? Math.floor(new Date(fromVal).getTime() / 1000) : 0;
            range.to = toVal ? Math.floor(new Date(toVal).getTime() / 1000) : 0;
            if (range.from > 0 && range.to > 0 && range.from > range.to) {
                PMD.toast('"From" must be before "To".', 'warning');
                return;
            }
            document.querySelectorAll('.preset').forEach(function (b) { b.classList.remove('active'); });
            load();
        });
        document.getElementById('clear-confirm-btn').addEventListener('click', async function () {
            const btn = this;
            btn.disabled = true;
            try {
                const result = await PMD.api('/api/history', { method: 'DELETE' });
                PMD.toast(result.message || 'History cleared.', 'success');
                // hide modal
                bootstrap.Modal.getInstance(document.getElementById('clearModal')).hide();
                load();
            } catch (err) {
                PMD.toast(err.message, 'error');
            } finally {
                btn.disabled = false;
            }
        });
    }

    PMD.initPage({
        active: 'history',
        title: 'Monitoring History',
        subtitle: 'Persisted snapshots stored in SQLite (monitoring_history table)',
        onReady: function () {
            range = presetRange(1440);
            buildChart();
            bindEvents();
            syncInputs();
            load();
        }
    });
})();
