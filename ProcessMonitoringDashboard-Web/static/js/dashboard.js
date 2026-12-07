/* =============================================================================
   dashboard.js - overview page: statistic cards + 5 live charts
   All data comes from GET /api/dashboard (real Linux /proc values).
   ========================================================================== */
(function () {
    'use strict';

    let cpuChart, memChart, statesChart, topCpuChart, topMemChart;
    let refreshTimer = null;

    function timeLabel(ms) {
        const d = new Date(ms);
        const pad = function (n) { return String(n).padStart(2, '0'); };
        return pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds());
    }

    function buildCharts() {
        const grid = PMD.gridOptions();
        cpuChart = new Chart(document.getElementById('cpuChart'), {
            type: 'line',
            data: { labels: [], datasets: [{
                label: 'CPU %', data: [], borderColor: PMD.colors.primary,
                backgroundColor: PMD.colors.primaryFill, fill: true, tension: 0.35,
                pointRadius: 0, borderWidth: 2
            }] },
            options: {
                maintainAspectRatio: false, responsive: true,
                scales: { x: grid, y: Object.assign({ min: 0, max: 100 }, grid) },
                plugins: { legend: { display: false } }
            }
        });
        memChart = new Chart(document.getElementById('memChart'), {
            type: 'line',
            data: { labels: [], datasets: [{
                label: 'RAM %', data: [], borderColor: PMD.colors.success,
                backgroundColor: PMD.colors.successFill, fill: true, tension: 0.35,
                pointRadius: 0, borderWidth: 2
            }] },
            options: {
                maintainAspectRatio: false, responsive: true,
                scales: { x: grid, y: Object.assign({ min: 0, max: 100 }, grid) },
                plugins: { legend: { display: false } }
            }
        });
        statesChart = new Chart(document.getElementById('statesChart'), {
            type: 'doughnut',
            data: {
                labels: ['Running', 'Sleeping', 'Stopped', 'Zombie', 'Idle (kernel)', 'Other'],
                datasets: [{
                    data: [0, 0, 0, 0, 0, 0],
                    backgroundColor: [PMD.colors.success, PMD.colors.primary, PMD.colors.warning,
                        PMD.colors.danger, PMD.colors.purple, '#64748B'],
                    borderWidth: 0, hoverOffset: 6
                }]
            },
            options: {
                maintainAspectRatio: false, responsive: true,
                cutout: '62%',
                plugins: { legend: { position: 'bottom' } }
            }
        });
        const barOptions = {
            indexAxis: 'y',
            maintainAspectRatio: false,
            responsive: true,
            scales: { x: Object.assign({ min: 0 }, grid), y: grid },
            plugins: { legend: { display: false } }
        };
        topCpuChart = new Chart(document.getElementById('topCpuChart'), {
            type: 'bar',
            data: { labels: [], datasets: [{
                label: 'CPU %', data: [], backgroundColor: PMD.colors.warningFill,
                borderColor: PMD.colors.warning, borderWidth: 1.5, borderRadius: 5
            }] },
            options: Object.assign({}, barOptions)
        });
        topMemChart = new Chart(document.getElementById('topMemChart'), {
            type: 'bar',
            data: { labels: [], datasets: [{
                label: 'Memory (MB)', data: [], backgroundColor: PMD.colors.purpleFill,
                borderColor: PMD.colors.purple, borderWidth: 1.5, borderRadius: 5
            }] },
            options: Object.assign({}, barOptions)
        });
    }

    function setText(id, value) {
        const el = document.getElementById(id);
        if (el) el.textContent = value;
    }

    function renderSystemInfo(system) {
        const el = document.getElementById('system-info');
        if (!el || !system) return;
        const item = function (k, v) {
            return '<div class="info-item"><div class="k">' + k + '</div><div class="v">' +
                PMD.escapeHtml(v) + '</div></div>';
        };
        const load = system.load || {};
        el.innerHTML =
            item('Hostname', system.hostname || '-') +
            item('Distribution', system.distro || '-') +
            item('Kernel', system.kernel || '-') +
            item('CPU Model', system.cpu_model || '-') +
            item('CPU Cores', String(system.core_count || '-')) +
            item('Uptime', system.uptime_human || '-') +
            item('Load Average', [load.one, load.five, load.fifteen].map(function (v) {
                return PMD.fmtNum(v, 2);
            }).join(' / ')) +
            item('Last Boot', system.boot_time || '-');
        PMD.icons();
    }

    async function load() {
        try {
            const data = await PMD.api('/api/dashboard');
            const c = data.cards;
            setText('card-total', PMD.fmtNum(c.total_processes, 0));
            setText('card-running', PMD.fmtNum(c.running_processes, 0));
            setText('card-sleeping', PMD.fmtNum(c.sleeping_processes, 0));
            setText('card-stopped', PMD.fmtNum(c.stopped_processes, 0));
            setText('card-cpu', PMD.fmtPct(c.cpu_usage));
            setText('card-ram', PMD.fmtPct(c.ram_usage));
            setText('card-mem-total', PMD.fmtMb(c.memory_total_mb));
            setText('card-mem-avail', PMD.fmtMb(c.memory_available_mb));
            setText('card-cpu-sub', (c.cpu_cores || '?') + ' cores');

            // history line charts
            const pts = data.cpu_history || [];
            const labels = pts.map(function (p) { return timeLabel(p.t); });
            const cpuData = pts.map(function (p) { return p.cpu; });
            const memData = pts.map(function (p) { return p.mem; });
            cpuChart.data.labels = labels;
            cpuChart.data.datasets[0].data = cpuData;
            cpuChart.update('none');
            memChart.data.labels = labels;
            memChart.data.datasets[0].data = memData;
            memChart.update('none');

            // states doughnut
            const s = data.process_states || {};
            statesChart.data.datasets[0].data =
                [s.running || 0, s.sleeping || 0, s.stopped || 0, s.zombie || 0, s.idle || 0, s.other || 0];
            statesChart.update('none');

            // top-5 bars
            const label = function (p) { return p.name + ' (' + p.pid + ')'; };
            topCpuChart.data.labels = (data.top_cpu || []).map(label);
            topCpuChart.data.datasets[0].data = (data.top_cpu || []).map(function (p) { return p.cpu; });
            topCpuChart.update('none');
            topMemChart.data.labels = (data.top_mem || []).map(label);
            topMemChart.data.datasets[0].data = (data.top_mem || []).map(function (p) { return p.rss_mb; });
            topMemChart.update('none');

            renderSystemInfo(data.system);
        } catch (err) {
            PMD.toast(err.message, 'error');
            if (refreshTimer) refreshTimer.stop();
        }
    }

    PMD.initPage({
        active: 'dashboard',
        title: 'Dashboard',
        subtitle: 'Live Linux process & resource overview - real /proc data, no simulation',
        onReady: function () {
            buildCharts();
            load();
            refreshTimer = PMD.autoRefresh(load);
            refreshTimer.start();
        }
    });
})();
