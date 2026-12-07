/* =============================================================================
   common.js - shared helpers for every page of the Process Monitoring Dashboard
   - fetch wrapper with CSRF header + JSON error envelope
   - sidebar / topbar construction
   - number / time formatting, state badges, toasts, loading & error blocks
   - Chart.js dark-theme defaults, auto-refresh interval from server settings
   ========================================================================== */

window.PMD = (function () {
    'use strict';

    // ---- settings cache (fetch once per page load) --------------------------
    let settingsCache = null;
    let settingsPromise = null;

    function getSettings(force) {
        if (settingsCache && !force) return Promise.resolve(settingsCache);
        if (settingsPromise && !force) return settingsPromise;
        settingsPromise = fetch('/api/settings', { headers: { 'X-Requested-With': 'XMLHttpRequest' } })
            .then(function (r) { return r.json(); })
            .then(function (data) {
                settingsCache = data && data.settings ? data.settings : {};
                return settingsCache;
            })
            .catch(function () {
                settingsCache = {};
                return settingsCache;
            });
        return settingsPromise;
    }

    function refreshIntervalMs() {
        if (!settingsCache || !settingsCache.frontend_refresh_ms) return 2000;
        const n = parseInt(settingsCache.frontend_refresh_ms, 10);
        return isNaN(n) ? 2000 : Math.min(Math.max(n, 500), 60000);
    }

    // ---- API wrapper ----------------------------------------------------------
    async function api(path, options) {
        options = options || {};
        const opts = Object.assign({}, options);
        opts.headers = Object.assign({ 'X-Requested-With': 'XMLHttpRequest' }, options.headers || {});
        if (opts.body && typeof opts.body === 'object') {
            opts.body = JSON.stringify(opts.body);
            opts.headers['Content-Type'] = 'application/json';
        }
        let resp;
        try {
            resp = await fetch(path, opts);
        } catch (e) {
            const err = new Error('Cannot reach the backend. Is the C++ server still running?');
            err.network = true;
            throw err;
        }
        const text = await resp.text();
        let data = null;
        try { data = JSON.parse(text); } catch (e) { /* non-JSON */ }
        if (!resp.ok) {
            const err = new Error((data && data.error) || 'Request failed (HTTP ' + resp.status + ')');
            err.status = resp.status;
            throw err;
        }
        return data;
    }

    // ---- navigation -------------------------------------------------------------
    const NAV_ITEMS = [
        { id: 'dashboard', href: '/', icon: 'layout-dashboard', label: 'Dashboard' },
        { id: 'processes', href: '/processes', icon: 'list', label: 'Running Processes' },
        { id: 'resources', href: '/resources', icon: 'cpu', label: 'System Resources' },
        { id: 'details', href: '/process_details', icon: 'search-code', label: 'Process Details' },
        { id: 'tree', href: '/process_tree', icon: 'git-fork', label: 'Process Tree' },
        { id: 'history', href: '/history', icon: 'history', label: 'Monitoring History' },
        { id: 'settings', href: '/settings', icon: 'settings', label: 'Settings' },
        { id: 'about', href: '/about', icon: 'info', label: 'About Project' }
    ];

    function buildSidebar(activeId) {
        const sidebar = document.getElementById('sidebar');
        if (!sidebar) return;
        let html = '';
        html += '<div class="sidebar-brand">' +
            '<div class="brand-icon"><i data-lucide="terminal"></i></div>' +
            '<div><div class="brand-title">Process Monitor</div>' +
            '<div class="brand-sub">Linux OS Dashboard</div></div></div>';
        html += '<nav class="sidebar-nav" aria-label="Primary navigation">';
        html += '<div class="nav-section">Monitoring</div>';
        NAV_ITEMS.slice(0, 5).forEach(function (item) {
            html += navLink(item, activeId);
        });
        html += '<div class="nav-section">System</div>';
        NAV_ITEMS.slice(5).forEach(function (item) {
            html += navLink(item, activeId);
        });
        html += '</nav>';
        html += '<div class="sidebar-footer"><span class="dot"></span>Server running &middot; OS Semester Project v1.0</div>';
        sidebar.innerHTML = html;
        icons();
    }

    function navLink(item, activeId) {
        const active = item.id === activeId ? ' active' : '';
        const current = item.id === activeId ? ' aria-current="page"' : '';
        return '<a class="nav-item' + active + '" href="' + item.href + '"' + current + '>' +
            '<i data-lucide="' + item.icon + '"></i><span>' + item.label + '</span></a>';
    }

    function buildTopbar(title, subtitle, actionsHtml) {
        const topbar = document.getElementById('topbar');
        if (!topbar) return;
        let html = '<div><h1>' + title + '</h1>';
        if (subtitle) html += '<div class="subtitle">' + subtitle + '</div>';
        html += '</div><div class="topbar-actions">' +
            '<span class="live-chip"><span class="dot"></span><span id="live-chip-text">Live</span></span>';
        if (actionsHtml) html += actionsHtml;
        html += '</div>';
        topbar.innerHTML = html;
        icons();
    }

    // ---- formatting ---------------------------------------------------------
    function escapeHtml(s) {
        if (s === null || s === undefined) return '';
        return String(s).replace(/[&<>"']/g, function (c) {
            return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
        });
    }

    function fmtNum(n, digits) {
        if (n === null || n === undefined || isNaN(n)) return '0';
        return Number(n).toLocaleString(undefined, {
            minimumFractionDigits: digits || 0,
            maximumFractionDigits: digits === undefined ? 1 : digits
        });
    }

    function fmtPct(n) { return fmtNum(n, 1) + '%'; }

    function fmtMb(mb) {
        if (mb === null || mb === undefined || isNaN(mb)) return '0';
        if (mb >= 1024) return fmtNum(mb / 1024, 2) + ' GB';
        return fmtNum(mb, 1) + ' MB';
    }

    function fmtKb(kb) { return fmtMb(kb / 1024); }

    function fmtTimestamp(msOrSec) {
        let ms = Number(msOrSec);
        if (!isFinite(ms)) return '-';
        if (ms < 100000000000) ms *= 1000;  // epoch seconds -> ms
        const d = new Date(ms);
        return d.toLocaleString(undefined, {
            year: 'numeric', month: 'short', day: '2-digit',
            hour: '2-digit', minute: '2-digit', second: '2-digit'
        });
    }

    function stateClass(state) {
        switch (state) {
            case 'R': return 'badge-running';
            case 'S': return 'badge-sleeping';
            case 'T': case 't': return 'badge-stopped';
            case 'Z': return 'badge-zombie';
            default: return 'badge-other';
        }
    }

    function stateBadge(state, stateName) {
        return '<span class="badge-soft ' + stateClass(state) + '">' +
            '<span class="b-dot"></span>' + escapeHtml(stateName || state || '?') + '</span>';
    }

    function meterClass(pct) {
        if (pct >= 85) return 'fill-danger';
        if (pct >= 60) return 'fill-warning';
        return 'fill-success';
    }

    function meterHtml(pct) {
        const p = Math.min(Math.max(pct || 0, 0), 100);
        return '<div class="meter ' + meterClass(p) + '"><span style="width:' + p.toFixed(1) + '%"></span></div>';
    }

    // ---- toasts ----------------------------------------------------------------
    const TOAST_ICONS = {
        success: 'check-circle-2',
        error: 'x-circle',
        warning: 'alert-triangle',
        info: 'info'
    };

    function toast(message, type, timeoutMs) {
        type = type || 'info';
        let stack = document.querySelector('.toast-stack');
        if (!stack) {
            stack = document.createElement('div');
            stack.className = 'toast-stack';
            stack.setAttribute('role', 'status');
            stack.setAttribute('aria-live', 'polite');
            stack.setAttribute('aria-atomic', 'false');
            document.body.appendChild(stack);
        }
        const el = document.createElement('div');
        el.className = 'pmd-toast toast-' + type;
        el.innerHTML = '<i data-lucide="' + (TOAST_ICONS[type] || 'info') + '"></i>' +
            '<div>' + escapeHtml(message) + '</div>';
        stack.appendChild(el);
        icons();
        const timeout = timeoutMs || (type === 'error' ? 6500 : 3800);
        setTimeout(function () {
            el.classList.add('leaving');
            setTimeout(function () { el.remove(); }, 320);
        }, timeout);
    }

    // ---- loading / error blocks -------------------------------------------------
    function loadingHtml(message) {
        return '<div class="loading-block"><div class="spinner"></div><div>' +
            escapeHtml(message || 'Loading live data from the C++ backend...') + '</div></div>';
    }

    function errorHtml(err) {
        const msg = err && err.message ? err.message : String(err);
        return '<div class="error-block"><i data-lucide="server-off"></i>' +
            '<div>Failed to load data</div><div class="detail">' + escapeHtml(msg) + '</div>' +
            '<button class="btn-pmd btn-outline-pmd" onclick="location.reload()">' +
            '<i data-lucide="refresh-cw"></i> Retry</button></div>';
    }

    // ---- Chart.js dark defaults ---------------------------------------------------
    function chartDefaults() {
        if (!window.Chart) return;
        Chart.defaults.color = '#425466';
        Chart.defaults.borderColor = 'rgba(20, 43, 69, 0.12)';
        Chart.defaults.font.family = '"Segoe UI", system-ui, -apple-system, sans-serif';
        Chart.defaults.font.size = 12;
        Chart.defaults.plugins.legend.labels.boxWidth = 12;
        Chart.defaults.plugins.legend.labels.boxHeight = 12;
        Chart.defaults.plugins.legend.labels.usePointStyle = true;
        Chart.defaults.animation.duration = 350;
    }

    const CHART_COLORS = {
        primary: '#0B7285',
        primaryFill: 'rgba(11, 114, 133, 0.14)',
        success: '#147D64',
        successFill: 'rgba(20, 125, 100, 0.14)',
        warning: '#946200',
        warningFill: 'rgba(148, 98, 0, 0.14)',
        danger: '#B42318',
        dangerFill: 'rgba(180, 35, 24, 0.14)',
        purple: '#6941C6',
        purpleFill: 'rgba(105, 65, 198, 0.14)'
    };

    function gridOptions() {
        return {
            grid: { drawBorder: false },
            ticks: { maxTicksLimit: 8 }
        };
    }

    // ---- page bootstrap -------------------------------------------------------------
    function initPage(config) {
        chartDefaults();
        buildSidebar(config.active);
        buildTopbar(config.title, config.subtitle, config.actions || '');
        getSettings().then(function () {
            if (typeof config.onReady === 'function') config.onReady();
        });
        return Promise.resolve();
    }

    function icons() {
        if (window.lucide && typeof window.lucide.createIcons === 'function') {
            window.lucide.createIcons();
        }
    }

    // ---- auto refresh helper -------------------------------------------------------
    function autoRefresh(fn, intervalMs) {
        let timer = null;
        return {
            start: function () {
                this.stop();
                timer = setInterval(fn, intervalMs || refreshIntervalMs());
            },
            stop: function () {
                if (timer) { clearInterval(timer); timer = null; }
            }
        };
    }

    // ---- datetime-local helpers (history page) ---------------------------------------
    function toLocalInputValue(date) {
        const pad = function (n) { return String(n).padStart(2, '0'); };
        return date.getFullYear() + '-' + pad(date.getMonth() + 1) + '-' + pad(date.getDate()) +
            'T' + pad(date.getHours()) + ':' + pad(date.getMinutes());
    }

    return {
        api: api,
        getSettings: getSettings,
        refreshIntervalMs: refreshIntervalMs,
        buildSidebar: buildSidebar,
        buildTopbar: buildTopbar,
        initPage: initPage,
        icons: icons,
        escapeHtml: escapeHtml,
        fmtNum: fmtNum,
        fmtPct: fmtPct,
        fmtMb: fmtMb,
        fmtKb: fmtKb,
        fmtTimestamp: fmtTimestamp,
        stateBadge: stateBadge,
        stateClass: stateClass,
        meterHtml: meterHtml,
        meterClass: meterClass,
        toast: toast,
        loadingHtml: loadingHtml,
        errorHtml: errorHtml,
        chartDefaults: chartDefaults,
        colors: CHART_COLORS,
        gridOptions: gridOptions,
        autoRefresh: autoRefresh,
        toLocalInputValue: toLocalInputValue,
        NAV_ITEMS: NAV_ITEMS
    };
})();
