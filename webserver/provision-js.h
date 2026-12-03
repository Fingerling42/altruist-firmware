#ifndef _PROVISION_JS_H
#define _PROVISION_JS_H

extern const char WEB_PAGE_PROVISION_JS[] PROGMEM = R"rawliteral(
/* Local-only sensor key install: 64-hex Ed25519 secret. No mnemonic on this page. */
(function (root) {
  'use strict';

  function parseHex32(raw) {
    var hex = String(raw || '').replace(/^0x/i, '').replace(/\s+/g, '');
    if (hex.length !== 64 || /[^0-9a-f]/i.test(hex)) return null;
    return hex.toLowerCase();
  }

  function bindPage() {
    var form = document.getElementById('provision-form');
    if (!form) return;
    var hexEl = document.getElementById('provision-hex');
    var ack = document.getElementById('provision-ack');
    var install = document.getElementById('provision-install');
    var status = document.getElementById('provision-status');
    function msg(text, kind) {
      if (!status) return;
      status.hidden = !text;
      status.textContent = text || '';
      status.className = 'ui-notice' + (kind === 'ok' ? ' ui-notice--ok' : kind === 'err' ? ' ui-notice--err' : '');
    }
    function sync() {
      install.disabled = !parseHex32(hexEl.value) || !ack.checked;
    }
    fetch('/api/sensor-key').then(function (r) { return r.json(); }).then(function (j) {
      var el = document.getElementById('provision-current');
      if (el) el.textContent = j.address || '—';
    }).catch(function () {
      var el = document.getElementById('provision-current');
      if (el) el.textContent = '—';
    });
    hexEl.addEventListener('input', function () { msg('', ''); sync(); });
    ack.addEventListener('change', sync);
    install.addEventListener('click', function () {
      var hex = parseHex32(hexEl.value);
      if (!hex || !ack.checked) {
        msg(form.getAttribute('data-err-hex') || '', 'err');
        return;
      }
      if (!window.confirm(form.getAttribute('data-confirm-install') || '')) return;
      install.disabled = true;
      fetch('/api/sensor-key', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ private_key: hex })
      }).then(function (r) { return r.json().then(function (j) { return { ok: r.ok, j: j }; }); })
        .then(function (pack) {
          if (!pack.ok || !pack.j.ok) throw new Error('install');
          hexEl.value = '';
          ack.checked = false;
          msg(form.getAttribute('data-ok-install') || '', 'ok');
        }).catch(function () {
          msg(form.getAttribute('data-err-install') || '', 'err');
          sync();
        });
    });
    sync();
  }

  if (typeof document !== 'undefined') {
    document.addEventListener('DOMContentLoaded', bindPage);
  }
})(typeof window !== 'undefined' ? window : globalThis);
)rawliteral";

#endif
