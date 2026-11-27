/* GBUC — golden-engine trace harness (plan.md §10.4, turn #52)
 *
 * Why: plan.md §3/§4 make Simbuino4Web the golden reference engine, and §10.4
 * requires its published hashes to match our core. To find WHERE our core
 * diverges, this harness runs the golden engine's own JS code headless (node)
 * on the same .hex and prints the same per-frame summary line as
 * tests/hostview.c, so a divergent frame can be found by diffing two lists.
 *
 * The golden engine is browser code: every file is wrapped in jQuery's
 * $(function(){...}) document-ready callback and Simulation.js touches the
 * canvas. We stub $ (call the ready function immediately) and the few DOM
 * objects, load the engine files in dependency order, and drive the CPU the
 * way Simulation.js does (AtmelProcessor.RunTo(Clock + ClockSpeed/FPS)).
 * Nothing in the engine is modified — plan.md §4 (read-only, derive-not-copy).
 *
 * Usage: node tests/golden/golden_trace.js <game.hex> [pressFrame]
 *        [releaseFrame] [frames] [traceFrom] [traceTo] [watchPcList]
 *        flags (anywhere, never positional): --audio (instantiate the engine's own
 *        AudioPlayer and print one `AF` audio line per frame), --audio-frames=N
 *        (stop printing AF lines after N frames), --script=c:v,c:v,... (audio-only
 *        scripted mode: run NO CPU, just write OCR2B = v at clock c, anchor --t0,
 *        window --n samples), --t0=N, --n=N.
 *
 * Positional arguments are the non-flag arguments in order, exactly as before
 * (progress.txt and plan.md §13 quote them); flags are stripped first, so every
 * invocation that worked before this file grew the audio side still works.
 */
'use strict';
const fs = require('fs');
const vm = require('vm');

const DIR = process.env.GOLDEN_DIR || '/home/willow/Arduino/Simbuino4Web-patched/Index_files/';

/* jQuery + DOM stubs: the engine only needs $(ready) and a focus() target. */
function $(fn) { if (typeof fn === 'function') fn(); return $; }
$.each = function (obj, cb) { for (const k in obj) cb(k, obj[k]); };
$.fn = {};
$.extend = function (a, b) { return Object.assign(a, b || {}); };
global.$ = $;
global.jQuery = $;
global.window = global;
global.self = global;
try { Object.defineProperty(global, 'navigator', { value: { userAgent: 'node' }, configurable: true }); } catch (e) {}
global.document = {
	/* AudioPlayer.js:16 does document.getElementById('unmute').addEventListener(...) in its
	 * ctor, so the element stub needs addEventListener or the ctor throws. */
	getElementById: () => ({ focus() {}, value: '', addEventListener() {} }),
	addEventListener() {},
	createElement: () => ({ style: {}, focus() {} }),
};
global.location = { search: '' };
try { Object.defineProperty(global, 'location', { value: global.location, configurable: true }); } catch (e) {}
/* Lcd.Init() wants a canvas 2D context: only getImageData/putImageData are used. */
function stub2d() {
	return {
		getImageData: (x, y, w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
		createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
		putImageData() {}, clearRect() {}, fillRect() {}, drawImage() {},
		fillStyle: '', strokeStyle: '', lineWidth: 1, font: '', textBaseline: '', textAlign: '',
		measureText: () => ({ width: 0 }), fillText() {}, save() {}, restore() {}, translate() {},
	};
}
global.URLSearchParams = class { constructor(s) {} get(k) { return null; } };
global.AudioContext = class {
	createBuffer(ch, len, rate) { return { getChannelData: () => new Float32Array(len), length: len }; }
	get currentTime() { return 0; }
	createGain() { return { connect() {}, gain: { value: 0 } }; }
	/* AudioPlayer.js:23-25 asks for a ScriptProcessor of BufferSize samples; the harness
	 * calls its onaudioprocess itself, so only the object shape has to exist. */
	createScriptProcessor(n, inCh, outCh) {
		return { onaudioprocess: null, connect() {}, disconnect() {}, bufferSize: n };
	}
	resume() { return Promise.resolve(); }
	get destination() { return {}; }
	get sampleRate() { return 44100; }
};

const FILES = [
	'class.js', 'FlagsRegister.js', 'MemoryMappedRegister.js', 'AtmelRegisters.js',
	'AtmelIO.js', 'AtmelProcessor.js', 'HexDecoder.js', 'Lcd.js', 'SPI.js',
	'Buttons.js', 'EEPROM.js', 'ADC.js', 'USART.js', 'SdDevice.js',
	'Bootloader.js', 'AudioPlayer.js', 'AtmelContext.js',
];
for (const f of FILES) {
	const src = fs.readFileSync(DIR + f, 'utf8');
	vm.runInThisContext(src, { filename: f });
}

/* Flags first, then the positionals in their old order (see the Usage block). */
const FLAGS = {}; const ARG = [];
for (const a of process.argv.slice(2)) {
	if (a.startsWith('--')) {
		const eq = a.indexOf('=');
		if (eq < 0) FLAGS[a.slice(2)] = '1';
		else FLAGS[a.slice(2, eq)] = a.slice(eq + 1);
	} else {
		ARG.push(a);
	}
}

/* Same driver as Simulation.js (its ctor): context, CPU, peripherals, LCD, ROM. */
const hexPath = ARG[0];
const pressAt = ARG[1] !== undefined ? +ARG[1] : -1;
const releaseAt = ARG[2] !== undefined ? +ARG[2] : -1;
const frames = ARG[3] !== undefined ? +ARG[3] : 60;

AtmelContext.Init();
AtmelProcessor.Init();
ADC.Init();
Buttons.Init();
SPI.Init();
USART.Init();
EEPROM.Init();
Lcd.Init(stub2d());
SdDevice.Init();
/* Simulation.js decodes the bootloader first, then the app (the .hex starts at 0
 * and the bootloader at 0x7800 jumps to it). Decode() writes flash words, so the
 * order must match the golden engine.
 *
 * THE ARGUMENT IS AN ARRAY OF LINES, NOT THE FILE TEXT: HexDecoder.Decode walks
 * `code[i]` and DecodeLine() treats each element as one record (HexDecoder.js:31,
 * :37-64), and Simulation.js:138 is the split this mirrors
 * (`text.replaceAll("\r","").split("\n")`). Passing the whole file as ONE string
 * decodes NOTHING: the first "line" is the entire file, so `code[0]` is ':' and
 * `byteCount != data.length` returns true, Decode returns at once, and the machine
 * runs the BOOTLOADER only — which is exactly what this harness did before 2026-11-25
 * (proof: the five corpus titles printed an identical landing-PC histogram
 * `0xFB7=5 0x16=3 0xFB9=3 …` and identical audio censuses with an app that differs by
 * 20 000 bytes, and lit=1021 is the bootloader's picture). The decode census printed
 * below is the guard that makes that failure visible from the first line.
 */
HexDecoder.Decode(Bootloader);
const h4 = (n) => (n < 0 ? '----' : n.toString(16).toUpperCase().padStart(4, '0'));
const BOOT_MIN = HexDecoder.minAddr, BOOT_MAX = HexDecoder.maxAddr;
const appLines = fs.readFileSync(hexPath, 'utf8').replace(/\r/g, '').split('\n');
const appOk = HexDecoder.Decode(appLines);
console.log(`decode: bootloader 0x${h4(BOOT_MIN)}..0x${h4(BOOT_MAX)}  ` +
	`app "${hexPath}" lines=${appLines.length} ok=${appOk} ` +
	`0x${h4(HexDecoder.minAddr)}..0x${h4(HexDecoder.maxAddr)} ` +
	`(${(HexDecoder.maxAddr - HexDecoder.minAddr + 1) / 2} flash words)`);
if (!appOk) console.log('decode: THE APP IS NOT IN FLASH — this run is the bootloader, not the game');
AtmelProcessor.InitInstrTable();

const CPF = Math.floor(AtmelProcessor.ClockSpeed / 60);

/* --keys=55=256,58=0 — a press schedule in the probes' encoding: frame=mask, mask
 * is a libretro joypad bitmask read in base 0 (A = 256 = 1<<8, B = 1, UP = 16,
 * DOWN = 32, LEFT = 64, RIGHT = 128, X/C = 512). Sticky like tests/probe_draw: a
 * mask holds until the next one, which is what a player's pad state is.
 *
 * Golden has no pad, so this drives the same signal the real UI drives:
 * Simulation.js:87-102 ProcessKey → Buttons.A().set(true), and Buttons.js:44-84
 * writes the PIN bit ("value ? 0 : 1", active low). Doing it here keeps the press
 * at the pin, where Buttons::update() samples it, instead of in the game's state. */
const keySched = FLAGS.keys === undefined ? [] : String(FLAGS.keys).split(',')
	.filter((s) => s.length)
	.map((s) => { const i = s.indexOf('='); return { f: +s.slice(0, i), m: +s.slice(i + 1) }; })
	.sort((a, b) => a.f - b.f);
const PAD_KEYS = [[0, 'B'], [4, 'Up'], [5, 'Down'], [6, 'Left'], [7, 'Right'],
	[8, 'A'], [9, 'C']];
function applyKeys(f) {
	let m = null;
	for (const k of keySched) if (k.f <= f) m = k.m;
	if (m === null) return;
	for (const [bit, name] of PAD_KEYS) Buttons[name]().set((m & (1 << bit)) !== 0);
}

/* Count interrupts taken: the vector table's jmp targets the CPU lands on. */
const vecSeen = new Map();
const frameVec = new Map();
const hexOf = (n) => n.toString(16).toUpperCase();
const litCount = () => Lcd.Pixels.reduce((a, b) => a + (b ? 1 : 0), 0);

/* ---------------------------------------------------------------------------
 * The audio side (plan2-port §4 P3 unit 3: the per-frame compare against golden).
 *
 * AudioPlayer.js is in FILES above, but the harness never instantiated it: the
 * golden engine creates it in Simulation.js:41, after AtmelContext.Init() and after
 * the Bootloader decode. Instantiating it here is what makes the OCR2B stream
 * visible on the golden side — its ctor (:44) subscribes to
 * AtmelContext.RAM[AtmelIO.OCR2B].OnRegisterChanged and reg_OnRegisterChanged
 * (:51-66) fills MixBuffer with `(newVal-128)/512` at
 * sampleNum = floor((Clock - StartCycle)/CyclesPerSample).
 *
 * Window protocol, stated because it is the one thing the harness chooses (the rest
 * is the engine's own code): a browser drains the 4096-sample ScriptProcessor every
 * 4096/44100 = 92.8 ms = 5.57 frames, and onaudioprocess re-arms StartCycle = Clock
 * and CurrentSample = 0 (:37-38). The harness calls the engine's OWN onaudioprocess
 * once per frame boundary, so each frame's stream starts at the frame's first cycle
 * (our side's t0 is the same anchor) and is a SLICE of the 4096-sample window:
 * n = floor(CyclesPerFrame / CyclesPerSample) = floor(266666/362) = 736 samples,
 * one more than our 735 — its sample clock is the fixed 362 cycles = 44 199 Hz,
 * 0.22 % fast against the 44 100 Hz the frame budget gives (plan2-port §2 D17).
 * Samples past the last write are the :35-38 pad of LastSample, CENSUSED as `pad=`.
 *
 * Scale: the engine emits floats (v-128)/512; multiplying by 32768 is exact (power
 * of two) and gives (v-128)*64, which is our int16 mapping (src/audio.h
 * GBUC_AUDIO_STEP), so the two sides are compared in the same units.
 * --------------------------------------------------------------------------- */
const AUDIO = FLAGS.audio !== undefined || FLAGS.script !== undefined;
let ap = null;
if (AUDIO) {
	ap = AudioPlayer.create();               /* Simulation.js:41 */
	if (!ap.Active) { console.log('audio: AudioPlayer.Active == false, no AudioContext — no audio lines'); ap = null; }
}
const CPS = ap ? ap.CyclesPerSample : 0;                     /* 362, AudioPlayer.js:24 */
const GOLD_N = ap ? Math.floor(CPF / CPS) : 0;               /* 736 per 266 666-cycle frame */
const AFR = FLAGS['audio-frames'] !== undefined ? +FLAGS['audio-frames'] : 1e9;

/* --peek=ADDR[,ADDR] (the braverats freeze leg): a 32-bit little-endian SRAM word of
 * the guest, printed on every frame line, so a game timer (the library's millis
 * counter at 0x18A) can be compared frame by frame with tests/probe_draw --peek=,
 * which reads the same bytes out of struct gbuc_ctx.sram. */
function peekFields() {
	if (FLAGS.peek === undefined) return '';
	let s = '';
	for (const a of FLAGS.peek.split(',')) {
		let v = 0;
		for (let k = 3; k >= 0; k--) {
			/* The engine's own read path (AtmelProcessor.js:174 RAM[address].get()):
			 * RAM is one flat array indexed by the byte address (regs 0..0x1F, I/O
			 * 0x20..0xFF, SRAM 0x100..0x8FF). AtmelContext has no get(addr). */
			const c = AtmelContext.RAM[+a + k].get();
			v = v * 256 + (c | 0);
		}
		s += ` peek0x${(+a).toString(16)}=0x${v.toString(16).padStart(8, '0')}`;
	}
	return s;
}
/* --lcdstream=1 (the golden twin of tests/probe_panelstream.c): count what the engine's
 * own Lcd really receives per frame. The engine's path is Lcd.js:31 `SPI.OnReceivedByte` →
 * `spi_OnReceivedByte` (Lcd.js:112), and THAT is the model:
 *   - SCE high (port C bit 1)  → the byte is DROPPED (Lcd.js:115);
 *   - DC high  (port C bit 2)  → 8 pixels at (CurrentX, CurrentY*8+i) (Lcd.js:119-123);
 *   - DC low, data == 0x00     → NOP (Lcd.js:129 — the engine's own NOP, this is the byte
 *                                our PCD8544 window decodes as display-control 0 = blank);
 *   - DC low, (data&0xf8)==0x20→ function set, ExtendedMode = data&1 (Lcd.js:132);
 *   - DC low, H==0: (data&0xf8)==0x40 → CurrentY = data&7; (data&0x80)==0x80 → CurrentX
 *     = data&0x7f (Lcd.js:140-144);  H==1 → nothing.
 * So the pins decide, exactly as in our probe. The counters below are the quantities F14
 * §7-8 needs: bytes per frame split data/command, how many data bytes are non-zero, the
 * command histogram (the 0x00 share is the candidate) and the panel writes.
 *
 * The mode fields are named after the controller (PCD8544 datasheet, plan.md §6.2):
 * 0x20/0x22 = NORMAL/INVERT (display mode), 0x21/0x23 = ALL-ON/ALL-OFF (all points),
 * 0x81 = set contrast, 0xA0/0xA1 = Power Save/Normal, 0xE6 = NOP, 0x25/0x26 = bias.
 * 0x00 in the command window is the display-control byte; in the data window (DC high)
 * it is the blank glyph column 0. */
let LS_n = 0, LS_drop = 0, LS_data = 0, LS_dnz = 0, LS_dsum = 0, LS_cmd = 0, LS_px = 0, LS_pxset = 0;
const LS_cmds = new Map();
/* --streambytes=N: keep the ordered (sce,dc,byte) triples of frame N (and only that frame)
 * so the page the app streamed can be located in the guest's SRAM — the byte stream is the
 * app's framebuffer image, and finding the RAM block it equals names the framebuffer. */
const LS_FRAME = FLAGS.streambytes !== undefined ? +FLAGS.streambytes : -1;
const LS_bytes = [];
if (FLAGS.lcdstream !== undefined) {
	const pinByte = () => Lcd.SCE_PORT.WriteRegister.get().get();   /* port C, the engine's own handle */
	SPI.OnReceivedByte.push((val) => {
		const p = pinByte();
		LS_n++;
		if (p & 2) { LS_drop++; return; }                            /* SCE high → dropped */
		if (p & 4) { LS_data++; LS_dsum = (LS_dsum + val) >>> 0; if (val) LS_dnz++; }
		else { LS_cmd++; LS_cmds.set(val, (LS_cmds.get(val) || 0) + 1); }
		if (LS_FRAME >= 0) LS_bytes.push([p & 2, p & 4, val]);
	});
	const origSetPixel = Lcd.SetPixel.bind(Lcd);
	Lcd.SetPixel = function (x, y, c) {
		LS_px++;
		if (Lcd.Pixels[y * Lcd.Width + x] !== (c ? 255 : 0)) LS_pxset++;
		return origSetPixel(x, y, c);
	};
}
const lcdStreamLine = () => `stream: n=${LS_n} dropped_sce=${LS_drop} data=${LS_data} data_nz=${LS_dnz} ` +
	`data_sum=${LS_dsum} cmd=${LS_cmd} pixels=${LS_px} pixels_changed=${LS_pxset} top: ` +
	[...LS_cmds].sort((a, b) => b[1] - a[1]).slice(0, 6)
		.map(([k, v]) => `0x${k.toString(16).padStart(2, '0')}=${v}`).join(' ');

const obuf = new Float32Array(4096);
const s16 = (x) => Math.round(x * 32768);
let ap_writes = 0, ap_padsum = 0, ap_filledsum = 0;
if (ap) {
	/* Count the writes the engine itself sees (its handler is already in the list; a
	 * second subscriber to the same register changes nothing in the fill). */
	AtmelContext.RAM[AtmelIO.OCR2B].OnRegisterChanged.push(() => { ap_writes++; });
}

function audioAnchor(cycle) {   /* re-arm the window at a frame boundary (:37-38) */
	AtmelContext.Clock = cycle;
	ap.Processor.onaudioprocess({ outputBuffer: { getChannelData: () => new Float32Array(ap.BufferSize) } });
}

/* Flush the golden window and return its first n samples in int16 units. */
function audioStream(n) {
	const filled = Math.min(n, Math.min(ap.CurrentSample, ap.BufferSize));
	ap.Processor.onaudioprocess({ outputBuffer: { getChannelData: () => obuf } });
	const s = new Array(n);
	for (let i = 0; i < n; i++) s[i] = s16(obuf[i]);
	ap_padsum += n - filled;
	ap_filledsum += filled;
	return { s, filled, pad: n - filled };
}

/* One comparable line per frame: the same column names tests/probe_audio --perframe
 * prints, so tools/audio-compare.sh can join the two engines frame by frame.
 * ac= and tone= are the audible axis the tg5040 buzz investigation added (plan2-port
 * §4 P3 unit 5), computed from this engine's OWN stream: ac = sqrt(rms^2 - mean^2)
 * removes the DC term a piezo passes no steady current through (plan.md §2), and
 * tone = 44100*chg/(2n) printed in Hz — the baseband the transitions describe. Both
 * sides use 44 100 Hz in the tone formula; this engine's own sample clock is the fixed
 * 362 cycles/sample = 44 199 Hz, the 0.22 % axis difference plan2-port §2 D17 already
 * records, so the tone column is comparable to ±0.3 Hz, not to the last digit. */
const acOf = (msq, mean) => Math.sqrt(Math.max(0, msq - mean * mean));
const toneOf = (chg, n) => 50 * 44100 * chg / n;
function audioLine(f, s, filled, pad, n) {
	let sum = 0, sq = 0, mn = 1e9, mx = -1e9, peak = 0, chg = 0;
	const tr = [];
	for (let i = 0; i < n; i++) {
		const v = s[i];
		sum += v; sq += v * v;
		if (v < mn) mn = v;
		if (v > mx) mx = v;
		if (Math.abs(v) > peak) peak = Math.abs(v);
		if (i && v !== s[i - 1]) { chg++; if (tr.length < 24) tr.push(i + ':' + v); }
	}
	console.log(`AF f=${f} n=${n} filled=${filled} pad=${pad} first=${s[0]} last=${s[n - 1]} ` +
		`min=${mn} max=${mx} mean=${(sum / n).toFixed(1)} rms=${Math.sqrt(sq / n).toFixed(1)} ` +
		`peak=${peak} chg=${chg} ac=${acOf(sq / n, sum / n).toFixed(1)} ` +
		`tone=${(toneOf(chg, n) / 100).toFixed(2)} tr=${tr.join(' ')}`);
}

/* Instruction-granularity SP trace: run the CPU one clock at a time and log
 * every PC whose execution changed SP. This is the golden side of the same
 * measurement tests/probe_restart.c does with --watchframe. */
const traceFrom = ARG[4] !== undefined ? +ARG[4] : -1;
const traceTo = ARG[5] !== undefined ? +ARG[5] : -1;
let lastSP = AtmelContext.SP.get(), nSpLog = 0;

/* PC watch list (the golden twin of probe_restart --watchpc): registers that
 * drive the stack plus the top-of-stack bytes, at every execution of a word. */
const watchPc = (ARG[6] || '').split(',').map(s => parseInt(s, 16)).filter(n => !isNaN(n));
const watchRegs = String(FLAGS.watchregs || '').split(',').filter(s => s.length)
	.map(s => parseInt(s, 10)).filter(n => !isNaN(n) && n >= 0 && n < 32);
let nPcLog = 0;
/* RAM is indexed by ADDRESS in the engine (AtmelContext.js:113 builds
 * R = range(0, NumRegs + NumIO + RAMSize); AtmelProcessor.js:174 reads
 * RAM[Z.get()], the harness's --peek uses RAM[a] and the .data copy at 0x100
 * peeks byte-for-byte against the flash image). So RAM[0x00..0x1F] are the
 * registers, RAM[0x20..0xFF] the I/O window, RAM[0x100..0x8FF] the 2 KB SRAM.
 * The old -0x100 offset read the byte 256 addresses BELOW the one asked for,
 * which silently shifted every stack dump this harness printed. */
const sram = (a) => (a >= 0x100 && a < 0x100 + AtmelContext.RAMSize) ? AtmelContext.RAM[a].get() : -1;
const reg = (r) => AtmelContext.RAM[r].get();   /* RAM[0..31] = the mapped R registers */
/* ---- scripted audio mode: no CPU, the engine's own fill on our write sequence.
 * This is the golden side of tests/board_test stage 18: the SAME (cycle, value)
 * pairs, the SAME per-frame anchor, the engine's own arithmetic. */
if (ap && FLAGS.script !== undefined) {
	const T0 = FLAGS.t0 !== undefined ? +FLAGS.t0 : 10000000;
	const n = FLAGS.n !== undefined ? +FLAGS.n : 735;
	const ev = String(FLAGS.script).split(',').filter(x => x.length)
		.map(x => x.split(':').map(Number));
	audioAnchor(T0);
	for (const [c, v] of ev) {
		AtmelContext.Clock = c;
		AtmelContext.RAM[AtmelIO.OCR2B].set(v & 0xff);
	}
	console.log(`script "${FLAGS.script}" t0=${T0} n=${n} cps=${CPS} ` +
		`StartCycle=${ap.StartCycle} CurrentSample=${ap.CurrentSample} LastSample=${ap.LastSample}`);
	const r = audioStream(n);
	audioLine(0, r.s, r.filled, r.pad, n);
	console.log(`window: buffer=${ap.BufferSize} filled=${Math.min(ap.BufferSize, ap.CurrentSample)} ` +
		`pad4096=${ap.BufferSize - Math.min(ap.BufferSize, ap.CurrentSample)} ` +
		`frames_per_window=${(ap.BufferSize * CPS / CPF).toFixed(2)} (the real cadence: 4096 samples ` +
		`per audio callback = ${CPS} cycles/sample; the harness flushes once per frame)`);
	process.exit(0);
}

if (ap) audioAnchor(AtmelContext.Clock);   /* frame 0 starts with the window anchored at Clock */

/* --sramdiff (the braverats freeze leg): print every SRAM byte that moves at a frame
 * boundary, with its old and new value. The twin of tests/probe_draw --sramdiff; a
 * game state byte (a mode, a button state, a counter) is found without knowing the
 * compiler's layout. SRAM is 0x100..0x8FF = RAM[addr], a plain MemoryMappedRegister,
 * so reading it here has no side effect. */
const sramPrev = new Array(0x900).fill(0);
function sramDiff(f) {
	if (!FLAGS.sramdiff) return;
	for (let a = 0x100; a < 0x900; a++) {
		const v = AtmelContext.RAM[a].get();
		if (v !== sramPrev[a]) {
			console.log(`   sram f=${f} 0x${a.toString(16).padStart(3, '0')} ` +
				`${sramPrev[a].toString(16).padStart(2, '0')}->${v.toString(16).padStart(2, '0')}`);
			sramPrev[a] = v;
		}
	}
}

const watchAt = (pc) => {
	if (!watchPc.includes(pc) || nPcLog >= 300) return;
	nPcLog++;
	const sp = AtmelContext.SP.get();
	const stack = [];
	for (let i = 0; i < 8; i++) stack.push(hexOf(sram(sp + i)).padStart(2, '0'));
	console.log(`   watch PC=0x${hexOf(pc).padStart(4, '0')} SP=${hexOf(sp).padStart(4, '0')} ` +
		`X=${hexOf(reg(0x1A) | (reg(0x1B) << 8)).padStart(4, '0')} ` +
		`Y=${hexOf(reg(0x1C) | (reg(0x1D) << 8)).padStart(4, '0')} ` +
		`Z=${hexOf(reg(0x1E) | (reg(0x1F) << 8)).padStart(4, '0')} ` +
		`r18:r23=${reg(0x12)}:${reg(0x13)}:${reg(0x14)}:${reg(0x15)}:${reg(0x16)}:${reg(0x17)} ` +
		`r24:r29=${reg(0x18)}:${reg(0x19)}:${reg(0x1A)}:${reg(0x1B)}:${reg(0x1C)}:${reg(0x1D)} ` +
		`stack=${stack.join(' ')}`);
	/* --watchregs=10,11,...: the extra registers a watch line should carry (2026-11-27, §F17:
	 * the app computes the byte it stores into TCCR1B as a 32-bit sum at words 0x2333..0x233A,
	 * `ld r18,Z / add r22,r18 / adc r23..r25 / st Z,r22` with Z = base+0x7E; the registers feeding
	 * that sum — r10:r13 the addends, r14:r15 the store pointer, r22:r25 the sum — are not in the
	 * fixed set above, so they are named on demand. The twin is tests/probe_restart --watchregs. */
	if (watchRegs.length)
		console.log(`   regs PC=0x${hexOf(pc).padStart(4, '0')} ` +
			watchRegs.map((r) => `r${r}=${hexOf(reg(r)).padStart(2, '0')}`).join(' '));
};

/* --watchaddr=0x4b0,0x4bc...: the probe_restart twin (see tests/probe_restart.c).
 * Same protocol: the 32-bit little-endian word is read after every step in the
 * traced frame range, so each line names the instruction that moved it. */
const addrWatch = (FLAGS.watchaddr === undefined ? '' : String(FLAGS.watchaddr))
	.split(',').filter((s) => s.length).map((s) => parseInt(s, 16)).filter((n) => !isNaN(n));
const addrPrev = addrWatch.map(() => -1);
let nAddrLog = 0;
const wordAt = (a) => (sram(a) < 0 || sram(a + 1) < 0 || sram(a + 2) < 0 || sram(a + 3) < 0)
	? -1
	: (sram(a) | (sram(a + 1) << 8) | (sram(a + 2) << 16) | (sram(a + 3) << 24)) >>> 0;
function addrWatchAt(f, pcBefore, sp) {
	if (nAddrLog >= 400) return;
	for (let i = 0; i < addrWatch.length; i++) {
		const v = wordAt(addrWatch[i]);
		if (v === addrPrev[i]) continue;
		nAddrLog++;
		console.log(`   A f=${f} 0x${addrWatch[i].toString(16).padStart(3, '0')} ` +
			`${addrPrev[i] < 0 ? '????????' : hexOf(addrPrev[i]).padStart(8, '0')}->` +
			`${hexOf(v).padStart(8, '0')} @pc=0x${hexOf(pcBefore).padStart(4, '0')} SP=${hexOf(sp).padStart(4, '0')}` +
			` Y=${hexOf(reg(0x1C) | (reg(0x1D) << 8)).padStart(4, '0')}` +
			` Z=${hexOf(reg(0x1E) | (reg(0x1F) << 8)).padStart(4, '0')}`);
		addrPrev[i] = v;
	}
}

/* --pcstats (the golden twin of tests/probe_restart --pcstats=FROM,TO): the histogram
 * of *executed* flash words in the traced frame range. The census the harness always
 * printed keeps one PC per frame (the frame-end PC), which is why the 2026-11-26 F14
 * comparison could only compare frame-end clusters; this is the whole executed set. */
const PCSTATS = FLAGS.pcstats !== undefined;
const PCSTATS_N_ARG = FLAGS.pcstats === undefined ? '1' : String(FLAGS.pcstats);
/* --flashdump=word[,word] (dev): print golden's own flash words, word-addressed, so a ROM
 * decode difference between the two engines becomes visible directly (§F14/§F17: golden never
 * executes words 0x6E1/0x6E6/0x6E7/0x2573/0x1B9C/0x233C that our core runs). */
if (FLAGS.flashdump !== undefined) {
	for (const w of String(FLAGS.flashdump).split(',')) {
		const a = parseInt(w, 16);
		console.log(`FLASH 0x${hexOf(a)}: ${hexOf(AtmelContext.Flash[a]).padStart(4,'0')} ${hexOf(AtmelContext.Flash[a+1]).padStart(4,'0')}`);
	}
}
const PCFIRST = new Set(FLAGS.pcfirst === undefined ? [] : String(FLAGS.pcfirst).split(',').map((x) => parseInt(x, 16)));
let pcSeen = new Map();
/* --pcset=FILE (dev): every executed PC of every step inside the traced frames, one word
 * address per line. Set comparison is the order-free way to compare a 4-cycles-per-instruction
 * engine with a cycle-exact one (§F14 add.17); golden's PCs are app word + 15, the compare
 * tool shifts them. */
const PCSET = [];

/* --frange=LO,HI (the golden twin of a bus-write hook): every SRAM change in the range,
 * attributed to the instruction that made it. RAM cells are plain values (AtmelContext.js:113),
 * they carry no OnRegisterChanged (only the SFR registers do), so the range is *sampled* once
 * per step inside the traced frame range — a traced frame is ~3 000 steps (see --pcstats), so
 * 504 cells × 3 000 steps is cheap. Used to name the writer of the Classic library's 504-byte
 * Display buffer: the frame-1 page stream matches SRAM 0x50D exactly. */
/* --frange=LO,HI now covers the WHOLE address space (0..0x8FF), so the register file is
 * watched too: RAM[0..31] are the mapped R registers (the `reg` helper above reads them with
 * .get(), RAM[0x100..] are plain numbers). 2026-11-27, §F14: the pair (r29,r28) = Y is not
 * SRAM, so the SRAM-only version could not name the writer of golden's Y = 0x04D8. */
const FR = FLAGS.frange !== undefined ? String(FLAGS.frange).split(',').map((s) => parseInt(s, 16)) : null;
const frRead = (a) => (a < 0x100 ? AtmelContext.RAM[a].get() : sram(a));
let frSnap = FR ? new Array(FR[1] - FR[0] + 1).fill(-2) : null;
const frW = new Map(); let frWrites = 0; let frFirst = [];
const frSample = (f, pc) => {
	if (!FR) return;
	for (let i = 0; i < frSnap.length; i++) {
		const v = frRead(FR[0] + i);
		if (v === frSnap[i]) continue;
		if (frSnap[i] !== -2) {
			const pcw = pc & 0xFFFF;
			frW.set(pcw, (frW.get(pcw) || 0) + 1);
			frWrites++;
			if (frFirst.length < 30) frFirst.push(`0x${(FR[0] + i).toString(16)}=${frSnap[i].toString(16)}>${v.toString(16)}@pc=0x${hexOf(pcw)}`);
			if (frFirst.length > 40) frFirst.length = 40;
			if (FLAGS.frmatch !== undefined && FR) {
				const want = String(FLAGS.frmatch).split(',').map((x) => parseInt(x, 16));
				if (want.length === 2 && v === want[1] && frSnap[i] !== -2)
					console.log(`FRMATCH cell 0x${(FR[0] + i).toString(16)} ` +
						`${frSnap[i].toString(16)}>${v.toString(16)} @f=${f} pc=0x${hexOf(pcw)} ` +
						`flash=${hexOf(AtmelContext.Flash[pcw]).padStart(4,'0')} ` +
						`next=${hexOf(AtmelContext.Flash[pcw + 1]).padStart(4,'0')} ` +
						`X=${hexOf(reg(26)|(reg(27)<<8))} Y=${hexOf(reg(28)|(reg(29)<<8))} ` +
						`Z=${hexOf(reg(30)|(reg(31)<<8))} SP=${hexOf(AtmelContext.SP.get())}`);
			}
		}
		frSnap[i] = v;
	}
};

for (let f = 0; f < frames; f++) {
	applyKeys(f);
	if (f === pressAt) Buttons.A().set(true);
	if (f === releaseAt) Buttons.A().set(false);
	const tracing = f >= traceFrom && f <= traceTo;
	if (FLAGS.ttrace !== undefined && f >= +(FLAGS.ttrace.split(',')[0] || 0) && f <= +(FLAGS.ttrace.split(',')[1] || 99)) {
		const st = () => `TCCR1B=${hexOf(AtmelContext.RAM[0x81].get())} TCNT1=${hexOf(AtmelContext.RAM[0x85].get())}${hexOf(AtmelContext.RAM[0x84].get())} ` +
			`OCR1A=${hexOf(AtmelContext.RAM[0x89].get())}${hexOf(AtmelContext.RAM[0x88].get())} TIMSK1=${hexOf(AtmelContext.RAM[0x7F].get())} ` +
			`TIFR1=${hexOf(AtmelContext.RAM[0x7D].get())} SREG=${hexOf(AtmelContext.SREG.get())}`;
		let last = '';
		const stopT = AtmelContext.Clock + CPF;
		let guard = 0;
		while (AtmelContext.Clock < stopT && guard++ < 200000) {
			const pcB = AtmelContext.PC;
			AtmelProcessor.RunTo(AtmelContext.Clock + 1);
			const line = st();
			if (line !== last) { console.log(`T f=${f} @0x${hexOf(pcB)} ${line}`); last = line; }
		}
		console.log(`T f=${f} end ${st()}`);
	}
	if (tracing) {
		const stop = AtmelContext.Clock + CPF;
		let prevPc = AtmelContext.PC;
		const pcFirstSeen = (FLAGS.pcfirst !== undefined && f === traceFrom) ? {} : (globalThis.__pfs || (globalThis.__pfs = {}));
	while (AtmelContext.Clock < stop) {
			watchAt(AtmelContext.PC);
			if (PCSTATS) pcSeen.set(AtmelContext.PC, (pcSeen.get(AtmelContext.PC) || 0) + 1);
			const pcBefore = AtmelContext.PC;
			if (FLAGS.pcset !== undefined) PCSET.push(pcBefore);
			frSample(f, pcBefore);
			const op = AtmelContext.Flash[pcBefore];
			AtmelProcessor.RunTo(AtmelContext.Clock + 1);
			/* Event stream (the golden twin of probe_restart --events): interrupts,
			 * calls, returns, jumps and every SP move, one normalized line each. */
			if (AtmelContext.PC !== prevPc) {
				const sp = hexOf(AtmelContext.SP.get()).padStart(4, '0');
				const H = (n) => hexOf(n).padStart(4, '0');
				if (AtmelContext.PC < 0x40) {
					console.log(`E VT ${H(AtmelContext.PC)} @${H(pcBefore)} SP=${sp}`);
					/* --vtregs: the timer/SREG state at every interrupt landing (the engine's own
					 * RAM cells, data-space index, plan.md §2's alias rule): §F17 needs to know which
					 * control values golden's Timer1 really acts on. */
					if (FLAGS.vtregs !== undefined && AtmelContext.PC === 0x16)
						console.log(`   VT0x16 regs: TCCR1A=${H(AtmelContext.RAM[0x80].get())} ` +
							`TCCR1B=${H(AtmelContext.RAM[0x81].get())} TIFR1=${H(AtmelContext.RAM[0x7D].get())} ` +
							`TIMSK1=${H(AtmelContext.RAM[0x7F].get())} TCNT1=${H(AtmelContext.RAM[0x85].get())}${H(AtmelContext.RAM[0x84].get())} ` +
							`OCR1A=${H(AtmelContext.RAM[0x89].get())}${H(AtmelContext.RAM[0x88].get())} ` +
							`SREG=${H(AtmelContext.SREG.get ? AtmelContext.SREG.get() : AtmelContext.SREG)} ` +
							`NextTimerEvent=${AtmelContext.NextTimerEvent} Last=${AtmelContext.LastTimerUpdate}`);
				}
				else if (op === 0x940E) console.log(`E CALL ${H(AtmelContext.PC)} @${H(pcBefore)} SP=${sp}`);
				else if (op === 0x940C) console.log(`E JMP ${H(AtmelContext.PC)} @${H(pcBefore)} SP=${sp}`);
				/* encodings measured from an avr-gcc ISR, not from memory: ret = 0x9508,
				 * reti = 0x9518 (the engine's own table row is 0x9518 too), icall = 0x9509
				 * (0x9405, which this line used first, is not an ATmega328P opcode). */
				else if (op === 0x9508 || op === 0x9518) console.log(`E ${op === 0x9508 ? 'RET' : 'RETI'} @${H(pcBefore)} SP=${sp}`);
				else if (op === 0x9509) console.log(`E ICALL @${H(pcBefore)} SP=${sp} target=${H(AtmelContext.PC)}`);
				else if (op === 0x9401) console.log(`E IJMP @${H(pcBefore)} SP=${sp} target=${H(AtmelContext.PC)}`);
				prevPc = AtmelContext.PC;
			}
			/* --pcfirst=<word list>: the first time each watched word is EXECUTED in a traced frame,
			 * with the full register set — the order question ("does the app copy its strings before
			 * or after the binary writes at 0x1B9C?", §F14's frame-0 divergence). */
			if (FLAGS.pcfirst !== undefined && PCFIRST.has(pcBefore & 0xFFFF) && !(pcBefore in pcFirstSeen)) {
				pcFirstSeen[pcBefore] = 1;
				console.log(`FIRST 0x${hexOf(pcBefore)} f=${f} op=${hexOf(AtmelContext.Flash[pcBefore])} ` +
					`X=${hexOf(reg(26)|(reg(27)<<8))} Y=${hexOf(reg(28)|(reg(29)<<8))} ` +
					`Z=${hexOf(reg(30)|(reg(31)<<8))} SP=${hexOf(AtmelContext.SP.get())} ` +
					`r24:r25=${hexOf(reg(24))}:${hexOf(reg(25))}`);
			}
			const sp = AtmelContext.SP.get();
			addrWatchAt(f, pcBefore, sp);
			if (sp !== lastSP && nSpLog < 4000) {
				nSpLog++;
				const w = AtmelContext.Flash[AtmelContext.PC];
				console.log(`   watch f=${f} PC=0x${hexOf(AtmelContext.PC)} ${hexOf(w).padStart(4, '0')} SP=${hexOf(sp).padStart(4, '0')} prev=${hexOf(lastSP).padStart(4, '0')}`);
				lastSP = sp;
			}
		}
	} else {
		AtmelProcessor.RunTo(AtmelContext.Clock + CPF);
		lastSP = AtmelContext.SP.get();
	}
	const pc = AtmelContext.PC, sp = AtmelContext.SP.get();
	vecSeen.set(pc, (vecSeen.get(pc) || 0) + 1);
	frameVec.clear();
	frameVec.set(pc, 1);
	/* Per-frame interrupt landings: the golden twin of probe_restart's w22/w32
	 * counters (0x16 = Timer1 COMPA, 0x20 = ADC). */
	console.log(`frame ${f}: PC=${hexOf(pc)} SP=${hexOf(sp)} ` +
		`x=${Lcd.CurrentX} y=${Lcd.CurrentY} lit=${litCount()} ` +
		`v16=${frameVec.get(0x16) || 0} v20=${frameVec.get(0x20) || 0}` + peekFields());
	if (FLAGS.sramdump !== undefined && f === +FLAGS.sramdump) {
		let line = `sramdump f=${f}`;
		for (let a = 0x100; a < 0x100 + AtmelContext.RAMSize; a++)
			line += ` ${sram(a).toString(16).padStart(2, '0').toUpperCase()}`;
		console.log(line);
	}
	if (FR) {
		console.log(`frange f=${f} 0x${FR[0].toString(16)}..0x${FR[1].toString(16)} writes=${frWrites} pcs=${frW.size} ` +
			[...frW.entries()].sort((a, b) => b[1] - a[1]).slice(0, 8)
				.map(([pc, c]) => `0x${hexOf(pc)}=${c}`).join(' '));
		if (frFirst.length) console.log(`   frange first: ${frFirst.join(' ')}`);
		frWrites = 0; frW.clear(); frFirst = [];
	}
	if (FLAGS.lcdstream !== undefined) {
		console.log(`frame ${f}: ${lcdStreamLine()}`);
		if (LS_FRAME === f && LS_bytes.length) {
			const d = LS_bytes.filter(([sce, dc]) => !sce && dc).map((t) => t[2]);
			console.log(`   stream f=${f} data bytes (${d.length}): ` +
				d.map((b) => b.toString(16).padStart(2, '0')).join(' '));
			/* Locate the streamed image in SRAM: the Classic library's Display streams its
			 * own 504-byte RAM buffer (DisplayClass::bufr), so a window of the stream that
			 * equals a contiguous SRAM block IS that buffer. Windows are tried at every
			 * offset because the app streams more than one page in a frame. */
			const RAMN = 0x100 + AtmelContext.RAMSize;
			for (const L of [504, 512, 256, 128]) {
				for (let off = 0; off + L <= d.length; off++) {
					for (let a = 0x100; a + L <= RAMN; a++) {
						let ok = true;
						for (let i = 0; i < L; i++) if (sram(a + i) !== d[off + i]) { ok = false; break; }
						if (ok) console.log(`   stream f=${f} window ${off}..${off + L - 1} == SRAM 0x${a.toString(16)} (len ${L})`);
					}
				}
			}
		}
		LS_n = LS_drop = LS_data = LS_dnz = LS_dsum = LS_cmd = LS_px = LS_pxset = 0;
		LS_cmds.clear();
		if (LS_FRAME === f) LS_bytes.length = 0;
	}
	if (PCSTATS) {
		const nsteps = [...pcSeen.values()].reduce((a, b) => a + b, 0);
		/* --pcstats=N (default 10): how many hot words per frame to print. §F14 addendum 7 needs
		 * the whole histogram to DIFF two frames as word sets (the 0x1C00/0x1C2C stream sites are
		 * not in the top 10 of a 3 600-step frame). */
		const PCSTATS_N = PCSTATS_N_ARG === '1' ? 10 : +PCSTATS_N_ARG;
		console.log(`pcstats f=${f} steps=${nsteps} distinct=${pcSeen.size} ` +
			[...pcSeen.entries()].sort((a, b) => b[1] - a[1]).slice(0, PCSTATS_N)
				.map(([pc, c]) => `0x${hexOf(pc)}=${c}`).join(' '));
		pcSeen = new Map();
	}
	if (ap && f < AFR) {
		const r = audioStream(GOLD_N);
		audioLine(f, r.s, r.filled, r.pad, GOLD_N);
	}
	sramDiff(f);
	if (FLAGS.fbdump !== undefined && String(FLAGS.fbdump).split(',').map(Number).includes(f)) {
		console.log(`   --- panel at frame ${f} (${Lcd.Width}x${Lcd.Height}, '#' = lit) ---`);
		for (let r = 0; r < Lcd.Height; r++) {
			let row = '  ';
			for (let c = 0; c < Lcd.Width; c++) row += Lcd.Pixels[r * Lcd.Width + c] ? '#' : '.';
			console.log(row);
		}
	}
}
if (ap) {
	console.log(`audio census: writes_seen=${ap_writes} cps=${CPS} n/frame=${GOLD_N} ` +
		`filled_sum=${ap_filledsum} pad_sum=${ap_padsum} start_cycle=${ap.StartCycle} ` +
		`buffer=${ap.BufferSize} (AudioPlayer.js:24/:37-38/:44/:51-66)`);
}
console.log('landing PC histogram: ' +
	[...vecSeen.entries()].sort((a, b) => b[1] - a[1]).slice(0, 8)
		.map(([pc, n]) => `0x${hexOf(pc)}=${n}`).join(' '));
if (FLAGS.pcset !== undefined)
	require('fs').writeFileSync(String(FLAGS.pcset),
		PCSET.map((p) => p.toString(16).padStart(4, '0')).join('\n') + '\n');
