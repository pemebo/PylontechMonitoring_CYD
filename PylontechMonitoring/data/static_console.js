// The SPA runs this script again on every visit: var keeps it re-runnable, and
// a new request number stops the polling of an earlier visit.
var CONSOLE_POLL_MS = 500;
var CONSOLE_WAIT_MS = 15000;
var consoleRequest  = (consoleRequest || 0) + 1;

function sendCmd() {
    const input = document.getElementById('cmdline');
    const cmd = input.value.trim();
    if (cmd.length === 0) return;

    input.value = '';
    runCmd(cmd);
}

function quickCmd(c) {
    runCmd(c);
}

// Send a command and ask for its response until it arrives. The device answers
// at once: 204 means "not yet". Only the newest request writes to the page.
async function runCmd(cmd) {
    const request = ++consoleRequest;
    const current = () => request === consoleRequest && document.getElementById('rawout');
    const show = text => {
        if (!current()) return;
        const box = document.getElementById('rawout');
        box.value = text;
        box.scrollTop = box.scrollHeight;
    };
    const query = encodeURIComponent(cmd);

    show(t('con.waiting'));
    try {
        const sent = await fetch('/req?code=' + query, { method: 'POST' });
        if (!sent.ok) return show(await sent.text());

        const end = Date.now() + CONSOLE_WAIT_MS;
        while (current() && Date.now() < end) {
            await new Promise(done => setTimeout(done, CONSOLE_POLL_MS));
            if (!current()) return;
            const r = await fetch('/api/lastframe?cmd=' + query);
            if (r.status !== 204) return show(await r.text());
        }
    } catch (e) {
        // connection lost: same message as no response
    }
    show(t('con.no_response'));
}

document.getElementById('cmdline').addEventListener('keydown', e => {
    if (e.key === 'Enter') {
        e.preventDefault();
        sendCmd();
    }
});
