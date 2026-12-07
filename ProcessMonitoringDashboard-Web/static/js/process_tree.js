/* =============================================================================
   process_tree.js - interactive parent/child hierarchy (GET /api/process-tree)
   Features: expand/collapse, selection highlight, filter with ancestor path,
   detail panel, orphan handling (missing parents become visible roots).
   ========================================================================== */
(function () {
    'use strict';

    let treeData = null;
    let selectedPid = null;
    let collapsed = new Set();
    let filterText = '';
    let refreshTimer = null;

    // ---- rendering ----------------------------------------------------------
    function nodeMatches(node) {
        if (!filterText) return true;
        const t = filterText.toLowerCase();
        return node.name.toLowerCase().includes(t) || String(node.pid).includes(t);
    }

    // a node is visible when it matches or one of its descendants matches
    function subtreeHasMatch(node) {
        if (nodeMatches(node)) return true;
        return (node.children || []).some(subtreeHasMatch);
    }

    function renderNode(node, depth) {
        if (!subtreeHasMatch(node)) return '';
        const isCollapsed = collapsed.has(node.pid) && (node.children || []).length > 0;
        const selected = node.pid === selectedPid ? ' selected' : '';
        const hasKids = (node.children || []).length > 0;
        const caretClass = hasKids
            ? (isCollapsed ? 'tree-caret' : 'tree-caret open')
            : 'tree-caret hidden-caret';
        let html = '<li class="tree-node' + (isCollapsed ? ' collapsed' : '') + '">' +
            '<div class="tree-row' + selected + '" data-pid="' + node.pid + '">' +
            '<button class="' + caretClass.trim() + '" data-caret="' + node.pid + '">' +
            '<i data-lucide="chevron-right"></i></button>' +
            PMD.stateBadge(node.state, node.state_name) +
            '<span class="tree-name">' + PMD.escapeHtml(node.name) + '</span>' +
            (node.kernel_thread ? '<span class="chip">kernel</span>' : '') +
            (node.orphan ? '<span class="chip" title="parent process no longer exists">orphan</span>' : '') +
            '<span class="tree-pid">pid ' + node.pid + (node.ppid ? ' · ppid ' + node.ppid : '') + '</span>' +
            '<span class="tree-cpu">cpu ' + PMD.fmtPct(node.cpu) + ' · ' + PMD.fmtMb(node.rss_mb) + '</span>' +
            '</div>';
        if ((node.children || []).length > 0) {
            html += '<ul>';
            node.children.forEach(function (child) { html += renderNode(child, depth + 1); });
            html += '</ul>';
        }
        html += '</li>';
        return html;
    }

    function renderTree() {
        const container = document.getElementById('tree-container');
        if (!treeData) {
            container.innerHTML = '<div class="error-block">Tree data unavailable.</div>';
            return;
        }
        let html = '<ul class="tree-root">';
        (treeData.tree || []).forEach(function (root) { html += renderNode(root, 0); });
        html += '</ul>';
        if (html === '<ul class="tree-root"></ul>') {
            html = '<div class="loading-block">No nodes match "' + PMD.escapeHtml(filterText) + '".</div>';
        }
        container.innerHTML = html;

        const summary = treeData.summary || {};
        document.getElementById('tree-stats').textContent =
            (summary.total || 0) + ' processes · snapshot ' + PMD.fmtTimestamp(treeData.generated_at);

        container.querySelectorAll('[data-caret]').forEach(function (btn) {
            btn.addEventListener('click', function (e) {
                e.stopPropagation();
                const pid = parseInt(btn.getAttribute('data-caret'), 10);
                if (collapsed.has(pid)) collapsed.delete(pid); else collapsed.add(pid);
                renderTree();
            });
        });
        container.querySelectorAll('.tree-row').forEach(function (row) {
            row.addEventListener('click', function () {
                selectPid(parseInt(row.getAttribute('data-pid'), 10));
            });
        });
        PMD.icons();
    }

    async function selectPid(pid) {
        selectedPid = pid;
        renderTree();
        const panel = document.getElementById('tree-detail');
        panel.innerHTML = '<div class="loading-block" style="padding:22px"><div class="spinner"></div></div>';
        try {
            const p = await PMD.api('/api/processes/' + pid);
            const row = function (k, v) {
                return '<tr><td>' + k + '</td><td class="mono">' + v + '</td></tr>';
            };
            panel.innerHTML =
                '<h3 style="font-size:15px;display:flex;align-items:center;gap:9px;margin:0 0 12px">' +
                PMD.escapeHtml(p.name) + ' ' + PMD.stateBadge(p.state, p.state_name) + '</h3>' +
                '<table class="kv-table">' +
                row('PID', p.pid) +
                row('PPID', p.ppid > 0 ? '<a href="/process_details?pid=' + p.ppid + '">' + p.ppid + '</a>' : String(p.ppid)) +
                row('User', PMD.escapeHtml(p.user)) +
                row('State', p.state_name + ' (' + p.state + ')') +
                row('CPU %', PMD.fmtPct(p.cpu)) +
                row('Memory', PMD.fmtMb(p.rss_mb)) +
                row('Threads', p.threads) +
                row('Start time', PMD.escapeHtml(p.start_time)) +
                row('Children', p.children_count) +
                row('Cmdline', p.cmdline ? PMD.escapeHtml(p.cmdline.slice(0, 140)) : '(kernel thread)') +
                '</table>' +
                '<div style="display:flex;gap:8px;margin-top:14px">' +
                '<a class="btn-pmd btn-outline-pmd btn-sm-pmd" href="/process_details?pid=' + p.pid + '">' +
                '<i data-lucide="maximize-2"></i> Full details</a>' +
                '</div>';
            PMD.icons();
        } catch (err) {
            panel.innerHTML = '<div class="error-block" style="padding:22px">' +
                '<div>' + PMD.escapeHtml(err.message) + '</div>' +
                '<div class="detail">The process exited after the tree was built - a typical ' +
                'race that the backend handles by re-reading /proc/[pid] directly.</div></div>';
            PMD.icons();
        }
    }

    async function load() {
        try {
            treeData = await PMD.api('/api/process-tree');
            renderTree();
        } catch (err) {
            document.getElementById('tree-container').innerHTML = PMD.errorHtml(err);
            PMD.icons();
            if (refreshTimer) refreshTimer.stop();
        }
    }

    function expandAll() {
        collapsed.clear();
        renderTree();
    }

    function collapseAll() {
        function walk(node) {
            if ((node.children || []).length > 0) {
                collapsed.add(node.pid);
                node.children.forEach(walk);
            }
        }
        (treeData.tree || []).forEach(walk);
        renderTree();
    }

    function bindEvents() {
        document.getElementById('tree-search').addEventListener('input', function (e) {
            filterText = e.target.value.trim();
            renderTree();
        });
        document.getElementById('expand-all-btn').addEventListener('click', expandAll);
        document.getElementById('collapse-all-btn').addEventListener('click', collapseAll);
        document.getElementById('tree-refresh-btn').addEventListener('click', load);
    }

    PMD.initPage({
        active: 'tree',
        title: 'Process Tree',
        subtitle: 'Parent-child relationships built from PPID fields in /proc/[pid]/stat',
        onReady: function () {
            bindEvents();
            load();
            refreshTimer = PMD.autoRefresh(load, 5000);
            refreshTimer.start();
        }
    });
})();
