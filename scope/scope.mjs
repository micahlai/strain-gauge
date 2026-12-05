import { SerialDecoder, CHANNEL_COUNT, STREAM_RATE, MAX_STREAM_RATE, SNAPSHOT_RATE, CAN_RATE, MV_PER_CODE } from './protocol.mjs';

const el = id => document.getElementById(id);
const plot = el('plot');
const ctx = plot.getContext('2d');
const colors = ['#72efbe', '#7cceff', '#f5cc78', '#ed9ac1', '#acb2ff', '#ffa184', '#bded7d', '#7ce4e6'];
const capacity = MAX_STREAM_RATE * 5 + 1;
const note = el('note').textContent;
const channels = colors.map((color, index) => {
  const button = document.createElement('button');
  button.className = 'channel';
  button.style.setProperty('--trace', color);
  button.innerHTML = `<span>CH${index}</span><output>—</output>`;
  button.setAttribute('aria-label', `Show channel ${index}`);
  button.setAttribute('aria-pressed', 'true');
  button.onclick = () => setChannel(button, button.getAttribute('aria-pressed') === 'false');
  el('channels').append(button);
  return button;
});

function setChannel(button, enabled) {
  button.setAttribute('aria-pressed', String(enabled));
  dirty = true;
}

function newHistory() {
  return { channels: colors.map(() => new Float32Array(capacity)), total: 0, rate: 0 };
}

let history = newHistory();
let frozen = null;
let sequence;
let lastAt = 0;
let recent = 0;
let lost = 0;
let port;
let reader;
let demoTimer;
let dirty = true;
let samplesPending = false;
let viewInterval = 1000 / Number(el('view-refresh').value);
let displayedAxis;
let lockedAxis;
let pendingRate;
let rateTimer;

const rateSelectable = rate => rate !== SNAPSHOT_RATE && rate !== CAN_RATE;

function record(samples, rate, id) {
  if (history.rate !== rate) {
    history = newHistory();
    history.rate = rate;
    sequence = undefined;
    if (frozen) {
      frozen = null;
      el('pause').textContent = 'Pause';
    }
    el('nominal').textContent = rate === CAN_RATE ? '250 S/s per ch' :
      rate === SNAPSHOT_RATE ? '4 snapshots/s' : `${rate / 1000} kS/s per ch`;
    el('sample-rate').disabled = !rateSelectable(rate);
    if (rate === CAN_RATE) {
      el('sample-rate').value = String(CAN_RATE);
      el('note').textContent = 'CEVTeensy CAN stream · 250 updates/s from the 4 kS/s strain-gauge ADC.';
    } else {
      el('note').textContent = rate === SNAPSHOT_RATE
        ? 'Bench firmware sends about 4 snapshots/s. Flash the scope UF2 for selectable sample rates.'
        : note;
    }
    if (rate === SNAPSHOT_RATE) el('window').value = '2000';
    if (reader && !pendingRate && rateSelectable(rate)) el('sample-rate').value = String(rate);
    dirty = true;
  }
  if (id !== undefined && sequence !== undefined) {
    const stride = (id - sequence) >>> 0;
    if (stride === 0) return;
    if (stride < 0x80000000) {
      const gap = stride - 1;
      lost += gap;
      if (gap >= capacity) {
        history.total = 0;
      } else {
        for (let i = 0; i < gap; i++) {
          const index = history.total++ % capacity;
          for (const trace of history.channels) trace[index] = NaN;
        }
      }
    } else {
      // A new firmware session reset its sequence.
      history.total = 0;
    }
  }
  sequence = id;
  const index = history.total++ % capacity;
  for (let ch = 0; ch < CHANNEL_COUNT; ch++) history.channels[ch][index] = samples[ch] * MV_PER_CODE;
  lastAt = performance.now();
  recent++;
  samplesPending = true;
}

function resetCapture() {
  history = newHistory();
  frozen = null;
  sequence = undefined;
  lastAt = 0;
  recent = 0;
  lost = 0;
  samplesPending = false;
  el('rate').textContent = '—';
  el('missing').textContent = '—';
  el('nominal').textContent = '—';
  el('pause').textContent = 'Pause';
  el('sample-rate').disabled = false;
  el('sample-rate').value = String(preferredRate);
  el('note').textContent = note;
  dirty = true;
}

function setStatus(label, active, detail) {
  el('status').textContent = label;
  el('status').dataset.active = active;
  if (detail) el('detail').textContent = detail;
}

function clearRateRequest() {
  clearTimeout(rateTimer);
  pendingRate = undefined;
  el('sample-rate').disabled = !rateSelectable(history.rate);
}

async function requestSampleRate() {
  const rate = Number(el('sample-rate').value);
  if (!port?.writable || !reader || rate === history.rate) return;
  const writer = port.writable.getWriter();
  clearRateRequest();
  pendingRate = rate;
  el('sample-rate').disabled = true;
  setStatus(`Requesting ${rate / 1000} kS/s`, true);
  rateTimer = setTimeout(() => {
    clearRateRequest();
    if (history.rate) el('sample-rate').value = String(history.rate);
    setStatus('Rate switch timed out', false);
    el('note').textContent = 'Flash the latest scope UF2 for selectable sample rates.';
  }, 2500);
  try {
    await writer.write(Uint8Array.of(0x30 + rate / 1000));
  } catch {
    clearRateRequest();
    if (history.rate) el('sample-rate').value = String(history.rate);
    setStatus('Rate switch failed', false);
  } finally {
    writer.releaseLock();
  }
}

el('connect').onclick = async () => {
  if (reader) {
    await reader.cancel();
    return;
  }
  if (!navigator.serial) {
    setStatus('USB unavailable', false, 'Open this localhost page in desktop Chrome or Edge for USB access.');
    return;
  }
  el('connect').disabled = true;
  try {
    port = await navigator.serial.requestPort();
    await port.open({ baudRate: 115200, bufferSize: 65536 });
    stopDemo();
    resetCapture();
    setStatus('Waiting for board', false, 'Waiting for ADC data. If the port is busy, close the serial monitor.');
    const decoder = new SerialDecoder((samples, rate, id) => {
      const label = rate === CAN_RATE ? 'CEVTeensy CAN live' : 'USB live';
      if (!pendingRate && el('status').textContent !== label &&
          !el('status').textContent.startsWith('Rate switch')) setStatus(label, true);
      const firstFrame = !history.rate;
      record(samples, rate, id);
      if (rate === pendingRate) {
        clearRateRequest();
        setStatus('USB live', true);
      }
      if (firstFrame && rateSelectable(rate) && preferredRate !== rate) {
        el('sample-rate').value = String(preferredRate);
        void requestSampleRate();
      }
    }, message => setStatus('ADC error', false, message));
    reader = port.readable.getReader();
    el('connect').textContent = 'Disconnect';
    el('connect').disabled = false;
    for (;;) {
      const { value, done } = await reader.read();
      if (done) break;
      decoder.feed(value);
    }
    setStatus('Disconnected', false, 'Reconnect the board or start the demo.');
  } catch (error) {
    const canceled = error.name === 'NotFoundError';
    if (!canceled) setStatus('USB connection failed', false,
      'Close other serial monitors, check the USB cable and reconnect.');
    if (canceled && !demoTimer) setStatus('Disconnected', false);
  } finally {
    clearRateRequest();
    reader?.releaseLock();
    reader = undefined;
    if (port?.readable || port?.writable) await port.close().catch(() => {});
    port = undefined;
    el('connect').textContent = 'Connect USB';
    el('connect').disabled = false;
  }
};

function stopDemo() {
  clearInterval(demoTimer);
  demoTimer = undefined;
  el('demo').textContent = 'Demo';
}

el('demo').onclick = async () => {
  if (demoTimer) {
    stopDemo();
    setStatus('Demo stopped', false);
    return;
  }
  if (reader) {
    setStatus('Disconnect USB first', false);
    return;
  }
  resetCapture();
  startDemo();
};

let preferredRate = STREAM_RATE;
function startDemo() {
  let next = 0;
  const start = performance.now();
  const rate = preferredRate;
  demoTimer = setInterval(() => {
    const target = Math.floor((performance.now() - start) * rate / 1000);
    next = Math.max(next, target - capacity);
    while (next < target) {
      const t = next / rate;
      const data = colors.map((_, i) => {
        const phase = t * Math.PI * 2 * (12 + i * 4) + i * .45;
        return (22 - i * 1.6) * Math.sin(phase) + 2 * Math.sin(phase * 3);
      });
      record(data.map(mv => Math.round(mv / MV_PER_CODE)), rate, next++);
    }
  }, 20);
  el('demo').textContent = 'Stop demo';
  setStatus('Demo running', true);
}

el('sample-rate').onchange = () => {
  preferredRate = Number(el('sample-rate').value);
  if (demoTimer) {
    stopDemo();
    resetCapture();
    startDemo();
  } else {
    void requestSampleRate();
  }
};

el('pause').onclick = () => {
  frozen = frozen ? null : { ...history, channels: history.channels.map(trace => trace.slice()) };
  el('pause').textContent = frozen ? 'Resume' : 'Pause';
  dirty = true;
};
el('window').onchange = el('center').onchange = () => { dirty = true; };
el('view-refresh').onchange = event => {
  viewInterval = 1000 / Number(event.target.value);
  dirty = true;
};
el('y-range').onchange = event => {
  el('lock-y').checked = false;
  el('lock-y').disabled = event.target.value !== 'auto';
  lockedAxis = null;
  dirty = true;
};
el('lock-y').onchange = event => {
  lockedAxis = event.target.checked ? displayedAxis : null;
  dirty = true;
};
el('all').onclick = () => channels.forEach(button => setChannel(button, true));
el('none').onclick = () => channels.forEach(button => setChannel(button, false));

new ResizeObserver(() => { dirty = true; }).observe(plot);

function range(values, start, end) {
  let min = Infinity, max = -Infinity, sum = 0, count = 0;
  for (let i = start; i < end; i++) {
    const value = values[i % capacity];
    if (!Number.isFinite(value)) continue;
    min = Math.min(min, value);
    max = Math.max(max, value);
    sum += value;
    count++;
  }
  return { min, max, mean: count ? sum / count : 0 };
}

function autoAxis(traces) {
  let floor = Math.min(...traces.map(({ min, offset }) => min - offset));
  let ceiling = Math.max(...traces.map(({ max, offset }) => max - offset));
  if (ceiling < floor) { floor = -50; ceiling = 50; }
  floor = Math.min(floor, 0);
  ceiling = Math.max(ceiling, 0);
  const span = Math.max(ceiling - floor, .005);
  const rawStep = span / 4;
  const power = 10 ** Math.floor(Math.log10(rawStep));
  const step = [1, 2, 2.5, 5, 10].find(n => n * power >= rawStep) * power;
  return {
    firstTick: Math.floor((floor - span * .08) / step),
    lastTick: Math.ceil((ceiling + span * .08) / step),
    step,
  };
}

function draw() {
  const { width, height } = plot.getBoundingClientRect();
  const dpr = window.devicePixelRatio || 1;
  const pixelWidth = Math.round(width * dpr), pixelHeight = Math.round(height * dpr);
  if (plot.width !== pixelWidth || plot.height !== pixelHeight) {
    plot.width = pixelWidth;
    plot.height = pixelHeight;
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, width, height);

  const buffer = frozen ?? history;
  const windowMs = Number(el('window').value);
  const intervals = Math.max(1, windowMs * (buffer.rate || STREAM_RATE) / 1000);
  const start = Math.max(0, buffer.total - Math.floor(intervals) - 1);
  const active = buffer.channels.flatMap((trace, i) => {
    const show = channels[i].getAttribute('aria-pressed') === 'true' && buffer.total;
    if (!show) return [];
    const limits = range(trace, start, buffer.total);
    return [{ trace, color: colors[i], ...limits, offset: el('center').checked ? limits.mean : 0 }];
  });
  const selectedRange = el('y-range').value;
  displayedAxis = selectedRange === 'auto'
    ? lockedAxis ?? autoAxis(active)
    : { firstTick: -4, lastTick: 4, step: Number(selectedRange) / 4 };
  if (el('lock-y').checked) lockedAxis = displayedAxis;
  const { firstTick, lastTick, step } = displayedAxis;
  const top = lastTick * step;
  const bottom = firstTick * step;

  const left = 75, right = width - 22, high = 27, low = height - 41;
  const x = i => right - (buffer.total - 1 - i) * (right - left) / intervals;
  const y = mv => high + (top - mv) * (low - high) / (top - bottom);
  ctx.font = '12px ui-monospace, monospace';
  ctx.fillStyle = '#a9bdc5';
  ctx.strokeStyle = '#263b47';
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.textAlign = 'right';
  const digits = Math.max(0, 1 - Math.floor(Math.log10(step)));
  for (let tick = firstTick; tick <= lastTick; tick++) {
    if (tick === 0) continue;
    const yy = y(tick * step);
    ctx.moveTo(left, yy);
    ctx.lineTo(right, yy);
    ctx.fillText((tick * step).toFixed(digits), left - 9, yy + 4);
  }
  ctx.fillStyle = '#e8f2f4';
  ctx.fillText('0', left - 9, y(0) + 4);
  ctx.fillStyle = '#a9bdc5';
  ctx.fillText(el('center').checked ? 'Δ mV' : 'mV', left - 9, 15);
  ctx.textAlign = 'center';
  for (let i = 0; i <= 5; i++) {
    const xx = left + (right - left) * i / 5;
    const ms = windowMs * (i - 5) / 5;
    ctx.moveTo(xx, high);
    ctx.lineTo(xx, low);
    ctx.fillText(windowMs >= 1000 ? `${ms / 1000} s` : `${ms} ms`, xx, low + 23);
  }
  ctx.stroke();
  ctx.beginPath();
  ctx.strokeStyle = '#78919e';
  ctx.moveTo(left, y(0));
  ctx.lineTo(right, y(0));
  ctx.stroke();

  ctx.save();
  ctx.beginPath();
  ctx.rect(left - 1, high - 1, right - left + 2, low - high + 2);
  ctx.clip();
  const stride = Math.max(1, Math.ceil(intervals / (right - left)));
  for (const { trace, color, offset } of active) {
    ctx.strokeStyle = ctx.fillStyle = color;
    ctx.lineWidth = 1.3;
    ctx.beginPath();
    let previous = false;
    for (let i = start; i < buffer.total; i += stride) {
      const end = Math.min(i + stride, buffer.total);
      let min = Infinity, max = -Infinity;
      for (let j = i; j < end; j++) {
        const value = trace[j % capacity];
        if (!Number.isFinite(value)) { min = Infinity; break; }
        min = Math.min(min, value);
        max = Math.max(max, value);
      }
      if (min === Infinity) { previous = false; continue; }
      const xx = x(i);
      const first = y(trace[i % capacity] - offset);
      if (previous) ctx.lineTo(xx, first);
      else ctx.moveTo(xx, first);
      if (stride > 1) {
        ctx.lineTo(xx, y(min - offset));
        ctx.lineTo(xx, y(max - offset));
        ctx.lineTo(xx, y(trace[(end - 1) % capacity] - offset));
      } else if (buffer.rate === SNAPSHOT_RATE) {
        ctx.fillRect(xx - 1.5, first - 1.5, 3, 3);
      }
      previous = true;
    }
    ctx.stroke();
  }
  ctx.restore();

  el('empty').hidden = Boolean(buffer.total);
  el('pause').disabled = !buffer.total;
  channels.forEach((button, i) => {
    const value = buffer.channels[i][(buffer.total - 1) % capacity];
    button.querySelector('output').textContent = Number.isFinite(value) ? `${value.toFixed(3)} mV` : '—';
  });
}

let nextPaint = 0;
function animate(now) {
  if (dirty || (!frozen && samplesPending && now + 1 >= nextPaint)) {
    dirty = false;
    if (!frozen) samplesPending = false;
    nextPaint = now + viewInterval;
    draw();
  }
  requestAnimationFrame(animate);
}
requestAnimationFrame(animate);

let lastRate = performance.now();
setInterval(() => {
  const now = performance.now();
  if (lastAt) {
    el('rate').textContent = `${Math.round(recent * 1000 / (now - lastRate)).toLocaleString()} /s`;
    el('missing').textContent = history.rate === SNAPSHOT_RATE ? '—' : lost.toLocaleString();
    if (reader && now - lastAt > 1500) setStatus('No recent frames', false);
  }
  recent = 0;
  lastRate = now;
}, 1000);
