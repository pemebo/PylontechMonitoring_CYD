// Backend replies stay in English; map the known responses for DISPLAY only.
var LOG_MSG_KEYS = {
    'Log level updated': 'log.msg_saved',
    'Missing body': 'log.msg_missing_body',
    'Invalid JSON': 'log.msg_invalid_json'
};

function logMsg(raw) {
    var key = LOG_MSG_KEYS[raw];
    return key ? t(key) : raw;
}

// true after a request without a valid password. Asking again by itself would
// open the browser's password dialog every 3 s; "Reload" tries again.
var logAuthRequired = false;
var logLevelLoaded = false;
// One request at a time: more would wait behind the open password dialog, and
// each could open another one after "Cancel".
var logLoading = false;
// A request to a device that went away would block the next ones. There is no
// limit until one succeeds, because the password dialog can stay open for long.
var logTimeoutMs = 10000;
var logGranted = false;

function logSetText(text) {
    const box = document.getElementById('logbox');
    if (!box) return;   // the user left the page
    const nearBottom =
        box.scrollHeight - box.scrollTop - box.clientHeight < 40;
    box.removeAttribute('data-i18n');   // a later translation pass must not restore "loading..."
    box.textContent = text;
    if (nearBottom) box.scrollTop = box.scrollHeight;
}

async function loadLog() {
    if (logLoading) return;
    logLoading = true;
    const ctl = new AbortController();
    const timer = logGranted ? setTimeout(() => ctl.abort(), logTimeoutMs) : 0;
    try {
        const r = await fetch('/api/log', { signal: ctl.signal });
        logGranted = r.ok;
        logAuthRequired = (r.status === 401);
        if (logAuthRequired) {
            logAutoRefresh(false);
            logSetText(t('layout.auth_required'));
            return;
        }
        if (!r.ok) throw new Error('HTTP ' + r.status);
        logSetText(await r.text());
        if (!window._logAutoTimer) logAutoRefresh(true);
        // A failure here must not hide the log; the next refresh tries again.
        if (!logLevelLoaded) loadLogLevel().catch(() => {});
    } catch (e) {
        logGranted = false;
        logSetText(t('log.err_loading'));
    } finally {
        clearTimeout(timer);
        logLoading = false;
    }
}

// Auto-refresh (3s) only while the log page is open and visible.
function logAutoRefresh(enable) {
    if (window._logAutoTimer) {
        clearInterval(window._logAutoTimer);
        window._logAutoTimer = null;
    }
    if (enable && !document.hidden && !logAuthRequired && document.getElementById('logbox')) {
        window._logAutoTimer = setInterval(loadLog, 3000);
    }
}

if (!window._logVisBound) {
    window._logVisBound = true;
    document.addEventListener("visibilitychange",
        () => logAutoRefresh(!document.hidden));
}

window.pageCleanup = function () {
    logAutoRefresh(false);
};

// Save stays disabled until the current levels are known; otherwise it would
// store the empty checkboxes.
async function loadLogLevel() {
    const r = await fetch('/api/log/level');
    if (!r.ok) return;
    const j = await r.json();
    if (logLevelLoaded || !document.getElementById('log_info')) return;

    document.getElementById('log_info').checked = j.info;
    document.getElementById('log_warn').checked = j.warn;
    document.getElementById('log_error').checked = j.error;
    document.getElementById('log_debug').checked = j.debug;
    document.getElementById('log_save').disabled = false;
    logLevelLoaded = true;
}

async function saveLogLevel() {
    let data = {
        info: document.getElementById('log_info').checked,
        warn: document.getElementById('log_warn').checked,
        error: document.getElementById('log_error').checked,
        debug: document.getElementById('log_debug').checked
    };

    let r = await fetch('/api/log/level', {
        method: 'POST',
        headers: {'Content-Type': 'application/json'},
        body: JSON.stringify(data)
    });

    const m = document.getElementById('logmsg');
    m.style.color = r.ok ? '#00ff00' : '#ff4444';
    m.innerText = logMsg(await r.text());
}

// Load log and log level on startup and refresh every 3s
loadLog();
logAutoRefresh(true);
