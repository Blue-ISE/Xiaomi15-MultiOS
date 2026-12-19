/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(__dirname, '../../MultiOS/slot_manager/ksu/webroot/main.js'), 'utf8');
const good = 'current=b\ntarget=a\nboot_id=11111111-1111-1111-1111-111111111111\nready=1\nswitchable=1\n';
const tick = () => new Promise(resolve => setImmediate(resolve));

async function page(status = good) {
  const elements = new Map();
  const commands = [];
  const context = vm.createContext({
    document: {
      getElementById(id) {
        if (!elements.has(id)) elements.set(id, {
          disabled: false, textContent: '', open: false, listeners: {},
          addEventListener(type, handler) { this.listeners[type] = handler; },
          showModal() { this.open = true; }, close() { this.open = false; },
        });
        return elements.get(id);
      },
    },
  });
  const sdk = new vm.SyntheticModule(['exec'], function () {
    this.setExport('exec', async command => {
      commands.push(command);
      return { errno: 0, stdout: command.endsWith(' status') ? status : '', stderr: '' };
    });
  }, { context });
  const module = new vm.SourceTextModule(source, { context });
  await module.link(specifier => {
    assert.equal(specifier, './kernelsu.js');
    return sdk;
  });
  await module.evaluate();
  await tick();
  return { el: id => elements.get(id), commands };
}

test('opening and canceling confirmation do not switch', async () => {
  const { el, commands } = await page();
  assert.equal(el('current').textContent, 'PixelOS');
  assert.equal(el('target').textContent, 'OS4');
  assert.equal(el('switch').disabled, false);
  el('switch').listeners.click();
  assert.equal(el('confirm').open, true);
  el('cancel').listeners.click();
  assert.equal(el('confirm').open, false);
  assert.equal(commands.length, 1);
});

test('confirmation sends exactly one fixed-target command with boot session', async () => {
  const { el, commands } = await page();
  el('switch').listeners.click();
  await el('proceed').listeners.click();
  await el('proceed').listeners.click();
  assert.equal(commands.length, 2);
  assert.equal(commands[1], 'sh /data/adb/modules/multios_switch/switchctl.sh switch a 11111111-1111-1111-1111-111111111111');
  assert.equal(el('switch').disabled, true);
});

test('invalid backend state cannot become a shell argument', async () => {
  const { el, commands } = await page(good.replace('target=a', 'target=a;reboot'));
  assert.equal(el('switch').disabled, true);
  await el('proceed').listeners.click();
  assert.equal(commands.length, 1);
});

test('known failed target stays visible but cannot request a switch', async () => {
  const { el, commands } = await page(good.replace('switchable=1', 'switchable=0\nblocked_reason=OS4 data key rejected'));
  assert.equal(el('current').textContent, 'PixelOS');
  assert.equal(el('target').textContent, 'OS4');
  assert.equal(el('switch').disabled, true);
  assert.match(el('message').textContent, /OS4 data key rejected/);
  el('switch').listeners.click();
  assert.equal(el('confirm')?.open ?? false, false);
  await el('proceed').listeners.click();
  assert.equal(commands.length, 1);
});
