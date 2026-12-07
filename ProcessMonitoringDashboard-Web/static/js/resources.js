/* =============================================================================
   resources.js - live CPU / RAM / disk monitoring page
   CPU history starts with the SQLite samples of the last hour (GET /api/history)
   and then appends live 1-per-poll points from GET /api/resources.
   ========================================================================== */
(function () {
    'use strict';

    let cpuHistoryChart, memDonut;
    let historyPoints = [];  // {t, cpu}
    let refreshTimer = null;

    function timeLabel(ms) {
        const d = new Date(ms);
        const pad = function (n) { return String(n).padStart(2, '0'); };
        return pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds());
    }

    function buildCharts() {
        const grid = PMD.gridOptions();
        cpuHistoryChart = new Chart(document.getElementById('cpuHistoryChart'), {
            type: 'line',
            data: {
                labels: [],
                datasets: [
                    { label: 'CPU %', data: [], borderColor: PMD.colors.primary,
                        backgroundColor: PMD.colors.primaryFill, fill: true, tension: 0.35,
                        pointRadius: 0, borderWidth: 2 },
                    { label: 'RAM %', data: [], borderColor: PMD.colors.success,
                        backgroundColor: PMD.colors.successFill, fill: true, tension: 0.35,
                        pointRadius: 0, borderWidth: 2 }
                ]
            },
            options: {
                maintainAspectRatio: false, responsive: true,
                scales: { x: grid, y: Object.assign({ min: 0, max: 100 }, grid) }
            }
        });
        memDonut = new Chart(document.getElementById('memDonut'), {
            type: 'doughnut',
            data: {
                labels: ['Used', 'Buffers/Cache', 'Available'],
                datasets: [{ data: [0, 0, 0],
                    backgroundColor: [PMD.colors.danger, PMD.colors.warning, PMD.colors.success],
                    borderWidth: 0, hoverOffset: 6 }]
            },
            options: {
                maintainAspectRatio: false, responsive: true, cutout: '62%',
                plugins: { legend: { position: 'bottom' } }
            }
        });
    }

    function itemHtml(k, v, mono) {
        return '<div class="info-item"><div class="k">' + k + '</div><div class="v' +
            (mono ? ' mono' : '') + '">' + PMD.escapeHtml(String(v)) + '</div></div>';
    }

    function renderCpu(cpu, system) {
        document.getElementById('cpu-overall').textContent = PMD.fmtPct(cpu.overall_percent);
        document.getElementById('cpu-cores').textContent =
            (cpu.core_count || '-') + ' online (' + (cpu.per_core || []).length + ' sampled)';
        const load = (system && system.load) || {};
        document.getElementById('cpu-load').textContent =
            [load.one, load.five, load.fifteen].map(function (v) { return PMD.fmtNum(v, 2); }).join(' / ');
        if (system && system.cpu_model) {
            document.getElementById('cpu-model-hint').textContent = system.cpu_model;
        }
        const meter = document.getElementById('cpu-meter');
        meter.className = 'meter ' + PMD.meterClass(cpu.overall_percent);
        meter.firstElementChild.style.width = Math.min(cpu.overall_percent, 100).toFixed(1) + '%';

        const grid = document.getElementById('per-core-grid');
        let html = '';
        (cpu.per_core || []).forEach(function (pct, i) {
            html += '<div class="core-tile"><div class="core-label">Core ' + i + '</div>' +
                '<div class="meter ' + PMD.meterClass(pct) + '"><span style="width:' +
                Math.min(pct, 100).toFixed(1) + '%"></span></div>' +
                '<div class="core-value">' + PMD.fmtPct(pct) + '</div></div>';
        });
        grid.innerHTML = html || '<span class="text-muted">Per-core data not available on this system.</span>';
    }

    function renderMemory(mem) {
        const used = mem.used_mb || 0;
        const buffers = (mem.buffers_mb || 0) + (mem.cached_mb || 0);
        const avail = mem.available_mb || 0;
        memDonut.data.datasets[0].data = [used, Math.max(buffers, 0), avail];
        memDonut.update('none');

        const el = document.getElementById('mem-details');
        el.innerHTML =
            itemHtml('Total RAM', PMD.fmtMb(mem.total_mb)) +
            itemHtml('Used RAM', PMD.fmtMb(used) + ' (' + PMD.fmtPct(mem.usage_percent) + ')') +
            itemHtml('Available RAM', PMD.fmtMb(avail)) +
            itemHtml('Free RAM', PMD.fmtMb(mem.free_mb)) +
            itemHtml('Buffers', PMD.fmtMb(mem.buffers_mb)) +
            itemHtml('Cached', PMD.fmtMb(mem.cached_mb)) +
            itemHtml('Swap Total', PMD.fmtMb(mem.swap_total_mb)) +
            itemHtml('Swap Used', PMD.fmtMb(mem.swap_used_mb));
        PMD.icons();
    }

    // Adaptive disk size units: cloud filesystems can report petabytes.
    function fmtGb(gb) {
        if (gb >= 1024 * 1024 * 1024) return PMD.fmtNum(gb / (1024 * 1024 * 1024), 2) + ' EB';
        if (gb >= 1024 * 1024) return PMD.fmtNum(gb / (1024 * 1024), 2) + ' PB';
        if (gb >= 1024) return PMD.fmtNum(gb / 1024, 2) + ' TB';
        return PMD.fmtNum(gb, 1) + ' GB';
    }

    function renderDisks(disks) {
        const el = document.getElementById('disk-table');
        let html = '<table class="data-table"><thead><tr>' +
            '<th>Device</th><th>Mount Point</th><th>Filesystem</th><th>Total</th>' +
            '<th>Used</th><th>Available</th><th style="min-width:180px">Utilization</th>' +
            '</tr></thead><tbody>';
        if (!disks || disks.length === 0) {
            html += '<tr><td colspan="7"><div class="loading-block" style="padding:20px">No filesystem data.</div></td></tr>';
        }
        (disks || []).forEach(function (d) {
            const trunc = function (s) {
                return '<span class="truncate" title="' + PMD.escapeHtml(s) + '">' +
                    PMD.escapeHtml(s) + '</span>';
            };
            html += '<tr>' +
                '<td class="mono">' + trunc(d.device) + '</td>' +
                '<td class="mono">' + trunc(d.mount_point) + '</td>' +
                '<td><span class="chip">' + PMD.escapeHtml(d.fs_type) + '</span></td>' +
                '<td>' + fmtGb(d.total_gb) + '</td>' +
                '<td>' + fmtGb(d.used_gb) + '</td>' +
                '<td>' + fmtGb(d.available_gb) + '</td>' +
                '<td>' + PMD.meterHtml(d.used_percent) +
                ' <span class="text-secondary">' + PMD.fmtPct(d.used_percent) + '</span></td></tr>';
        });
        html += '</tbody></table>';
        el.innerHTML = html;
    }

    function renderSystem(system) {
        const el = document.getElementById('system-info-grid');
        el.innerHTML =
            itemHtml('Hostname', system.hostname || '-') +
            itemHtml('Distribution', system.distro || '-') +
            itemHtml('Kernel Release', system.kernel || '-') +
            itemHtml('Architecture', system.arch || '-') +
            itemHtml('CPU Model', system.cpu_model || '-') +
            itemHtml('CPU Cores', String(system.core_count || '-')) +
            itemHtml('Uptime', system.uptime_human || '-') +
            itemHtml('Last Boot', system.boot_time || '-');
        PMD.icons();
    }

    function pushHistoryPoint(cpu, mem) {
        const now = Date.now();
        historyPoints.push({ t: now, cpu: cpu, mem: mem });
        // keep ~15 minutes of client-side points
        while (historyPoints.length > 900) historyPoints.shift();
        cpuHistoryChart.data.labels = historyPoints.map(function (p) { return timeLabel(p.t); });
        cpuHistoryChart.data.datasets[0].data = historyPoints.map(function (p) { return p.cpu; });
        cpuHistoryChart.data.datasets[1].data = historyPoints.map(function (p) { return p.mem; });
        cpuHistoryChart.update('none');
    }

    async function seedHistoryFromDb() {
        try {
            const to = Math.floor(Date.now() / 1000);
            const from = to - 3600;
            const data = await PMD.api('/api/history?from=' + from + '&to=' + to + '&limit=720');
            historyPoints = (data.rows || []).map(function (r) {
                return { t: r.t * 1000, cpu: r.cpu, mem: r.mem };
            });
            pushHistoryPoint(0, 0);  // redraw with seeded data
        } catch (err) { /* seeding is optional */ }
    }

    async function load() {
        try {
            const data = await PMD.api('/api/resources');
            renderCpu(data.cpu, data.system);
            renderMemory(data.memory);
            renderDisks(data.disks);
            renderSystem(data.system);
            pushHistoryPoint(data.cpu.overall_percent, data.memory.usage_percent);
        } catch (err) {
            PMD.toast(err.message, 'error');
            if (refreshTimer) refreshTimer.stop();
        }
    }

    PMD.initPage({
        active: 'resources',
        title: 'System Resources',
        subtitle: 'CPU, RAM and disk measured directly from the kernel - no simulated values',
        onReady: function () {
            buildCharts();
            seedHistoryFromDb();
            load();
            refreshTimer = PMD.autoRefresh(load);
            refreshTimer.start();
        }
    });
})();
