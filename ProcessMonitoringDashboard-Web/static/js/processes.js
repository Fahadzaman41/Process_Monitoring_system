/* =============================================================================
   processes.js - full process table: search / sort / filter / pagination /
   safe SIGTERM termination via POST /api/processes/{pid}/terminate
   ========================================================================== */
(function () {
    'use strict';

    const requestedState = new URLSearchParams(window.location.search).get('state');
    const validStates = ['all', 'R', 'S', 'D', 'T', 'Z', 'I'];

    const state = {
        search: '',
        filter: validStates.indexOf(requestedState) >= 0 ? requestedState : 'all',
        sort: 'cpu',
        order: 'desc',
        page: 1,
        pageSize: 50,
        autoRefresh: true,
        timer: null
    };

    let terminateModal = null;
    let pendingPid = null;
    let refreshing = false;

    // ---- table rendering -----------------------------------------------------
    function render(data) {
        const container = document.getElementById('table-container');
        const summary = data.summary || {};
        const cols = [
            { key: 'pid', label: 'PID', sortable: true },
            { key: 'name', label: 'Process Name', sortable: true },
            { key: 'user', label: 'Username', sortable: false },
            { key: 'state', label: 'State', sortable: true },
            { key: 'cpu', label: 'CPU %', sortable: true },
            { key: 'mem', label: 'Memory (MB)', sortable: true },
            { key: 'mempct', label: 'Mem %', sortable: false },
            { key: 'ppid', label: 'Parent PID', sortable: false },
            { key: 'start', label: 'Start Time', sortable: false },
            { key: 'actions', label: 'Actions', sortable: false }
        ];

        let html = '<table class="data-table"><thead><tr>';
        cols.forEach(function (col) {
            if (col.sortable) {
                let arrowHtml = '';
                const sortKey = col.sortKey || col.key;
                if (state.sort === sortKey) {
                    arrowHtml = '<span class="sort-arrow">' + (state.order === 'asc' ? '▲' : '▼') + '</span>';
                }
                html += '<th class="sortable" data-sort="' + sortKey + '">' + col.label + arrowHtml + '</th>';
            } else {
                html += '<th>' + col.label + '</th>';
            }
        });
        html += '</tr></thead><tbody>';

        const procs = data.processes || [];
        if (procs.length === 0) {
            html += '<tr><td colspan="10"><div class="loading-block" style="padding:26px">' +
                'No processes match the current search / filter.</div></td></tr>';
        }
        procs.forEach(function (p) {
            html += '<tr>' +
                '<td class="mono">' + p.pid + '</td>' +
                '<td><a href="/process_details?pid=' + p.pid + '">' + PMD.escapeHtml(p.name) + '</a></td>' +
                '<td class="text-secondary">' + PMD.escapeHtml(p.user) + '</td>' +
                '<td>' + PMD.stateBadge(p.state, p.state_name) + '</td>' +
                '<td>' + PMD.fmtPct(p.cpu) + '</td>' +
                '<td>' + PMD.fmtMb(p.rss_mb) + '</td>' +
                '<td>' + PMD.fmtPct(p.mem_percent) + '</td>' +
                '<td class="mono">' + p.ppid + '</td>' +
                '<td class="text-secondary" title="' + PMD.escapeHtml(p.start_time) + '">' +
                PMD.escapeHtml(p.start_time.slice(5)) + '</td>' +
                '<td><div style="display:flex;gap:6px">' +
                '<a class="btn-pmd btn-outline-pmd btn-sm-pmd" href="/process_details?pid=' + p.pid + '" title="View details"><i data-lucide="eye"></i></a>' +
                '<button class="btn-pmd btn-sm-pmd btn-icon-danger terminate-btn" data-pid="' + p.pid +
                '" data-name="' + PMD.escapeHtml(p.name) + '" title="Send SIGTERM"><i data-lucide="square"></i></button>' +
                '</div></td></tr>';
        });
        html += '</tbody></table>';
        container.innerHTML = html;

        // pagination info + buttons
        const pg = data.pagination || {};
        document.getElementById('page-info').textContent =
            'Showing ' + procs.length + ' of ' + (pg.total || 0) + ' processes' +
            ' (page ' + (pg.page || 1) + ' / ' + (pg.total_pages || 1) + ')' +
            ' — snapshot: ' + PMD.fmtTimestamp(data.generated_at);
        renderPageButtons(pg);

        // sortable headers
        container.querySelectorAll('th.sortable').forEach(function (th) {
            th.addEventListener('click', function () {
                const key = th.getAttribute('data-sort');
                if (state.sort === key) {
                    state.order = state.order === 'asc' ? 'desc' : 'asc';
                } else {
                    state.sort = key;
                    state.order = key === 'name' ? 'asc' : 'desc';
                }
                state.page = 1;
                load();
            });
        });
        // terminate buttons
        container.querySelectorAll('.terminate-btn').forEach(function (btn) {
            btn.addEventListener('click', function () {
                askTerminate(parseInt(btn.getAttribute('data-pid'), 10), btn.getAttribute('data-name'));
            });
        });
        PMD.icons();
    }

    function renderPageButtons(pg) {
        const wrap = document.getElementById('page-buttons');
        let html = '<button class="page-btn" id="page-prev"' + (pg.page <= 1 ? ' disabled' : '') +
            '>&laquo;</button>';
        const total = pg.total_pages || 1;
        const current = pg.page || 1;
        const pages = [];
        for (let p = 1; p <= total; ++p) {
            if (p === 1 || p === total || Math.abs(p - current) <= 2) pages.push(p);
        }
        let last = 0;
        pages.forEach(function (p) {
            if (p - last > 1) html += '<span class="text-muted">…</span>';
            html += '<button class="page-btn' + (p === current ? ' active' : '') +
                '" data-page="' + p + '">' + p + '</button>';
            last = p;
        });
        html += '<button class="page-btn" id="page-next"' + (current >= total ? ' disabled' : '') +
            '>&raquo;</button>';
        wrap.innerHTML = html;
        wrap.querySelectorAll('[data-page]').forEach(function (b) {
            b.addEventListener('click', function () {
                state.page = parseInt(b.getAttribute('data-page'), 10);
                load();
            });
        });
        const prev = document.getElementById('page-prev');
        const next = document.getElementById('page-next');
        if (prev) prev.addEventListener('click', function () {
            if (state.page > 1) { state.page--; load(); }
        });
        if (next) next.addEventListener('click', function () {
            if (state.page < total) { state.page++; load(); }
        });
    }

    // ---- data loading ----------------------------------------------------------
    function buildQuery() {
        const params = new URLSearchParams();
        if (state.search) params.set('search', state.search);
        if (state.filter !== 'all') params.set('state', state.filter);
        params.set('sort', state.sort);
        params.set('order', state.order);
        params.set('page', state.page);
        params.set('page_size', state.pageSize);
        return '/api/processes?' + params.toString();
    }

    async function load() {
        if (refreshing) return;
        refreshing = true;
        try {
            const data = await PMD.api(buildQuery());
            render(data);
        } catch (err) {
            PMD.toast(err.message, 'error');
            if (state.timer) state.timer.stop();
        } finally {
            refreshing = false;
        }
    }

    // ---- safe termination ----------------------------------------------------------
    function askTerminate(pid, name) {
        pendingPid = pid;
        document.getElementById('terminate-message').innerHTML =
            'Do you really want to terminate <strong>' + PMD.escapeHtml(name) +
            '</strong> (PID <span class="mono">' + pid + '</span>)?';
        if (!terminateModal) terminateModal = new bootstrap.Modal('#terminateModal');
        terminateModal.show();
    }

    async function confirmTerminate() {
        if (!pendingPid) return;
        const btn = document.getElementById('terminate-confirm-btn');
        btn.disabled = true;
        try {
            const result = await PMD.api('/api/processes/' + pendingPid + '/terminate', { method: 'POST' });
            PMD.toast(result.message || 'SIGTERM sent.', 'success');
            terminateModal.hide();
            load();
        } catch (err) {
            PMD.toast(err.message, 'error');
        } finally {
            btn.disabled = false;
            pendingPid = null;
        }
    }

    // ---- events ---------------------------------------------------------------
    function bindEvents() {
        let searchTimer = null;
        document.getElementById('search-input').addEventListener('input', function (e) {
            clearTimeout(searchTimer);
            searchTimer = setTimeout(function () {
                state.search = e.target.value.trim();
                state.page = 1;
                load();
            }, 300);
        });
        document.getElementById('state-filter').addEventListener('change', function (e) {
            state.filter = e.target.value;
            state.page = 1;
            load();
        });
        document.getElementById('page-size').addEventListener('change', function (e) {
            state.pageSize = parseInt(e.target.value, 10);
            state.page = 1;
            load();
        });
        document.getElementById('refresh-btn').addEventListener('click', loadManual);
        document.getElementById('auto-refresh').addEventListener('change', function (e) {
            state.autoRefresh = e.target.checked;
            if (state.autoRefresh) startTimer(); else state.timer.stop();
        });
        document.getElementById('terminate-confirm-btn').addEventListener('click', confirmTerminate);
    }

    async function loadManual() {
        // manual refresh: ask the backend to rescan /proc immediately
        try {
            const url = buildQuery() + '&fresh=1';
            const data = await PMD.api(url);
            render(data);
            PMD.toast('Process table refreshed from /proc.', 'info', 1800);
        } catch (err) {
            PMD.toast(err.message, 'error');
        }
    }

    function startTimer() {
        if (state.timer) state.timer.stop();
        state.timer = PMD.autoRefresh(load);
        state.timer.start();
    }

    // ---- page bootstrap -------------------------------------------------------------
    PMD.initPage({
        active: 'processes',
        title: 'Running Processes',
        subtitle: 'Every entry is read live from the Linux /proc filesystem',
        onReady: function () {
            document.getElementById('state-filter').value = state.filter;
            bindEvents();
            load();
            startTimer();
        }
    });
})();
