/* =============================================================================
   process_details.js - single-process view (GET /api/processes/{pid})
   Reads ?pid= from the URL, shows full detail, supports safe termination.
   ========================================================================== */
(function () {
    'use strict';

    let pid = null;
    let terminateModal = null;
    let autoTimer = null;
    let lastData = null;

    function pidFromUrl() {
        const params = new URLSearchParams(window.location.search);
        const raw = params.get('pid');
        if (raw === null) return null;
        const n = parseInt(raw, 10);
        return (isNaN(n) || n < 1) ? null : n;
    }

    function infoItem(k, v, mono) {
        return '<div class="info-item"><div class="k">' + k + '</div><div class="v' +
            (mono ? ' mono' : '') + '">' + (v === '' || v === undefined ? '-' : v) + '</div></div>';
    }

    function renderDetail(p) {
        lastData = p;
        const container = document.getElementById('detail-container');

        const actionsHtml =
            '<a class="btn-pmd btn-outline-pmd" href="/processes"><i data-lucide="arrow-left"></i> Back to table</a>' +
            '<button class="btn-pmd btn-outline-pmd" id="refresh-btn"><i data-lucide="refresh-cw"></i> Refresh</button>' +
            '<label style="display:inline-flex;align-items:center;gap:7px;cursor:pointer;font-size:13px">' +
            '<input type="checkbox" id="auto-refresh-toggle"> Auto-refresh</label>' +
            '<button class="btn-pmd btn-danger-pmd" id="terminate-btn"><i data-lucide="square"></i> Terminate</button>';

        let html = '<div class="panel"><div class="panel-header">' +
            '<h2><i data-lucide="scan-search"></i> ' + PMD.escapeHtml(p.name) +
            ' <span class="mono text-secondary">PID ' + p.pid + '</span> ' +
            PMD.stateBadge(p.state, p.state_name) + '</h2>' +
            '<div style="display:flex;gap:8px;flex-wrap:wrap">' + actionsHtml + '</div></div>' +
            '<div class="panel-body">';

        html += '<div class="info-grid">' +
            infoItem('Process ID (PID)', String(p.pid), true) +
            infoItem('Parent PID (PPID)', p.ppid > 0
                ? '<a href="/process_details?pid=' + p.ppid + '">' + p.ppid + '</a>' +
                  (p.parent_name ? ' (' + PMD.escapeHtml(p.parent_name) + ')' : '')
                : String(p.ppid), true) +
            infoItem('Username', PMD.escapeHtml(p.user)) +
            infoItem('User ID (UID)', String(p.uid), true) +
            infoItem('State', p.state_name + ' (' + PMD.escapeHtml(p.state) + ')') +
            infoItem('Threads', PMD.fmtNum(p.threads, 0)) +
            infoItem('CPU Usage (delta)', PMD.fmtPct(p.cpu)) +
            infoItem('Total CPU Time', PMD.fmtNum(p.cpu_time_seconds, 2) + ' s') +
            infoItem('Resident Memory (RSS)', PMD.fmtMb(p.rss_mb) + ' (' + PMD.fmtPct(p.mem_percent) + ')') +
            infoItem('Virtual Memory', PMD.fmtMb(p.virt_mb)) +
            infoItem('Start Time', PMD.escapeHtml(p.start_time), true) +
            infoItem('Priority / Nice', p.priority + ' / ' + p.nice, true) +
            infoItem('Open File Descriptors', p.open_fds >= 0 ? String(p.open_fds) : 'permission denied', true) +
            infoItem('Child Processes', PMD.fmtNum(p.children_count, 0)) +
            infoItem('Executable', p.exe_path && p.exe_path !== '-'
                ? '<span class="mono">' + PMD.escapeHtml(p.exe_path) + '</span>' : '(unreadable / kernel thread)') +
            infoItem('Kernel Thread', p.kernel_thread ? 'Yes (empty cmdline)' : 'No') +
            '</div>';

        html += '<h3 style="font-size:14px;margin:20px 0 8px">Command Line (/proc/' + p.pid + '/cmdline)</h3>' +
            '<div class="cmdline-box">' + (p.cmdline ? PMD.escapeHtml(p.cmdline) : '(empty - kernel thread)') + '</div>';

        html += '<h3 style="font-size:14px;margin:20px 0 8px">Process State Context (OS course view)</h3>' +
            '<table class="kv-table">' +
            '<tr><td>Scheduling state</td><td>' + PMD.escapeHtml(p.state_name) +
            ' - see docs/os_concepts.md for the 5-state model mapping</td></tr>' +
            '<tr><td>Nice value (scheduling priority hint)</td><td>' + p.nice +
            ' (lower = higher priority, range -20..19)</td></tr>' +
            '<tr><td>Context switches</td><td>visible in <span class="mono">/proc/' + p.pid + '/status</span> (voluntary/involuntary)</td></tr>' +
            '</table>';

        html += '</div></div>';
        container.innerHTML = html;

        bindDetailEvents();
        PMD.icons();
    }

    function renderNotFound(err) {
        const container = document.getElementById('detail-container');
        container.innerHTML =
            '<div class="panel"><div class="panel-body">' +
            '<div class="error-block"><i data-lucide="search-x"></i>' +
            '<div>' + PMD.escapeHtml(err.message || 'Process not available') + '</div>' +
            '<div class="detail">The process may have exited between listing and detail lookup, or the PID ' +
            'was reused by the kernel. PID reuse is handled by comparing start-time fields.</div>' +
            '<div style="display:flex;gap:8px">' +
            '<a class="btn-pmd btn-outline-pmd" href="/processes"><i data-lucide="arrow-left"></i> Back to process table</a>' +
            '<a class="btn-pmd btn-outline-pmd" href="/process_tree"><i data-lucide="git-fork"></i> Open process tree</a>' +
            '</div></div></div></div>';
        PMD.icons();
    }

    function bindDetailEvents() {
        const refreshBtn = document.getElementById('refresh-btn');
        if (refreshBtn) refreshBtn.addEventListener('click', load);
        const terminateBtn = document.getElementById('terminate-btn');
        if (terminateBtn) terminateBtn.addEventListener('click', function () {
            document.getElementById('terminate-message').innerHTML =
                'Do you really want to terminate <strong>' + PMD.escapeHtml(lastData.name) +
                '</strong> (PID <span class="mono">' + lastData.pid + '</span>)?';
            if (!terminateModal) terminateModal = new bootstrap.Modal('#terminateModal');
            terminateModal.show();
        });
        const toggle = document.getElementById('auto-refresh-toggle');
        if (toggle) toggle.addEventListener('change', function (e) {
            if (e.target.checked) {
                autoTimer = setInterval(load, 3000);
            } else if (autoTimer) {
                clearInterval(autoTimer);
                autoTimer = null;
            }
        });
    }

    async function load() {
        try {
            const data = await PMD.api('/api/processes/' + pid);
            renderDetail(data);
        } catch (err) {
            renderNotFound(err);
        }
    }

    async function confirmTerminate() {
        const btn = document.getElementById('terminate-confirm-btn');
        btn.disabled = true;
        try {
            const result = await PMD.api('/api/processes/' + pid + '/terminate', { method: 'POST' });
            PMD.toast(result.message || 'SIGTERM sent.', 'success');
            if (terminateModal) terminateModal.hide();
            setTimeout(load, 400);
        } catch (err) {
            PMD.toast(err.message, 'error');
        } finally {
            btn.disabled = false;
        }
    }

    PMD.initPage({
        active: 'details',
        title: 'Process Details',
        subtitle: 'Full metadata of one PID, read directly from /proc/[pid]/{stat,status,statm,cmdline}',
        onReady: function () {
            pid = pidFromUrl();
            const confirmBtn = document.getElementById('terminate-confirm-btn');
            if (confirmBtn) confirmBtn.addEventListener('click', confirmTerminate);
            if (pid === null) {
                renderNotFound(new Error('No valid ?pid= parameter in the URL.'));
            } else {
                load();
            }
        }
    });
})();
