/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

import { exec } from './kernelsu.js';

const ctl = '/data/adb/modules/multios_switch/switchctl.sh';
const names = { a: 'OS4', b: 'PixelOS' };
const $ = id => document.getElementById(id);
let state = null;
let switching = false;
const validId = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/;

async function refresh() {
  if (switching) return;
  state = null;
  $('switch').disabled = true;
  $('refresh').disabled = true;
  $('message').textContent = '正在读取设备状态…';
  try {
    const { errno, stdout, stderr } = await exec(`sh ${ctl} status`);
    if (errno !== 0) throw new Error(stderr || stdout || '读取状态失败');
    const next = Object.fromEntries(stdout.trim().split('\n').map(line => line.split('=')));
    if (!names[next.current] || !names[next.target] || next.current === next.target || !validId.test(next.boot_id) || next.ready !== '1' || !['0', '1'].includes(next.switchable)) {
      throw new Error('设备状态不完整，请稍后刷新');
    }
    state = next;
    $('current').textContent = names[state.current];
    $('target').textContent = names[state.target];
    $('currentSlot').textContent = `${state.current.toUpperCase()} 槽`;
    $('targetSlot').textContent = `${state.target.toUpperCase()} 槽`;
    $('switch').textContent = `切换到 ${names[state.target]}`;
    $('message').textContent = state.switchable === '1' ? '系统已就绪，可以切换。' : (state.blocked_reason || '目标系统尚未通过返回启动验收，切换已暂停。');
    $('switch').disabled = state.switchable !== '1';
  } catch (error) {
    $('current').textContent = '暂不可用';
    $('target').textContent = '—';
    $('currentSlot').textContent = '—';
    $('targetSlot').textContent = '—';
    $('message').textContent = error.message;
  } finally {
    $('refresh').disabled = false;
  }
}

$('switch').addEventListener('click', () => {
  if (!state || state.switchable !== '1' || switching) return;
  $('confirmTitle').textContent = `重启进入 ${names[state.target]}？`;
  $('confirm').showModal();
});
$('cancel').addEventListener('click', () => $('confirm').close());
$('proceed').addEventListener('click', async () => {
  if (!state || state.switchable !== '1' || switching) return;
  const request = { ...state };
  switching = true;
  $('confirm').close();
  $('switch').disabled = $('refresh').disabled = true;
  $('message').textContent = `正在切换到 ${names[request.target]}，手机即将重启…`;
  try {
    const { errno, stdout, stderr } = await exec(`sh ${ctl} switch ${request.target} ${request.boot_id}`);
    if (errno !== 0) throw new Error(stderr || stdout || '切换请求失败');
    $('message').textContent = '重启请求已发送。';
  } catch (error) {
    switching = false;
    state = null;
    $('message').textContent = error.message;
    $('refresh').disabled = false;
  }
});
$('refresh').addEventListener('click', refresh);
refresh();
