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
 *        [releaseFrame] [frames]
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
	getElementById: () => ({ focus() {}, value: '' }),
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

/* Same driver as Simulation.js (its ctor): context, CPU, peripherals, LCD, ROM. */
const hexPath = process.argv[2];
const pressAt = process.argv[3] !== undefined ? +process.argv[3] : -1;
const releaseAt = process.argv[4] !== undefined ? +process.argv[4] : -1;
const frames = process.argv[5] !== undefined ? +process.argv[5] : 60;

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
 * order must match the golden engine. */
HexDecoder.Decode(Bootloader);
HexDecoder.Decode(fs.readFileSync(hexPath, 'utf8'));
AtmelProcessor.InitInstrTable();

const CPF = Math.floor(AtmelProcessor.ClockSpeed / 60);

/* Count interrupts taken: the vector table's jmp targets the CPU lands on. */
const vecSeen = new Map();
const frameVec = new Map();
const hexOf = (n) => n.toString(16).toUpperCase();
const litCount = () => Lcd.Pixels.reduce((a, b) => a + (b ? 1 : 0), 0);

/* Instruction-granularity SP trace: run the CPU one clock at a time and log
 * every PC whose execution changed SP. This is the golden side of the same
 * measurement tests/probe_restart.c does with --watchframe. */
const traceFrom = process.argv[6] !== undefined ? +process.argv[6] : -1;
const traceTo = process.argv[7] !== undefined ? +process.argv[7] : -1;
let lastSP = AtmelContext.SP.get(), nSpLog = 0;

/* PC watch list (the golden twin of probe_restart --watchpc): registers that
 * drive the stack plus the top-of-stack bytes, at every execution of a word. */
const watchPc = (process.argv[8] || '').split(',').map(s => parseInt(s, 16)).filter(n => !isNaN(n));
let nPcLog = 0;
const sram = (a) => (a >= 0x100 && a < 0x100 + AtmelContext.RAMSize) ? AtmelContext.RAM[a - 0x100].get() : -1;
const reg = (r) => AtmelContext.RAM[r].get();   /* RAM[0..31] = the mapped R registers */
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
		`r24:r29=${reg(0x18)}:${reg(0x19)}:${reg(0x1A)}:${reg(0x1B)}:${reg(0x1C)}:${reg(0x1D)} ` +
		`stack=${stack.join(' ')}`);
};

for (let f = 0; f < frames; f++) {
	if (f === pressAt) Buttons.A().set(true);
	if (f === releaseAt) Buttons.A().set(false);
	const tracing = f >= traceFrom && f <= traceTo;
	if (tracing) {
		const stop = AtmelContext.Clock + CPF;
		let prevPc = AtmelContext.PC;
		while (AtmelContext.Clock < stop) {
			watchAt(AtmelContext.PC);
			const pcBefore = AtmelContext.PC;
			const op = AtmelContext.Flash[pcBefore];
			AtmelProcessor.RunTo(AtmelContext.Clock + 1);
			/* Event stream (the golden twin of probe_restart --events): interrupts,
			 * calls, returns, jumps and every SP move, one normalized line each. */
			if (AtmelContext.PC !== prevPc) {
				const sp = hexOf(AtmelContext.SP.get()).padStart(4, '0');
				const H = (n) => hexOf(n).padStart(4, '0');
				if (AtmelContext.PC < 0x40) console.log(`E VT ${H(AtmelContext.PC)} @${H(pcBefore)} SP=${sp}`);
				else if (op === 0x940E) console.log(`E CALL ${H(AtmelContext.PC)} @${H(pcBefore)} SP=${sp}`);
				else if (op === 0x940C) console.log(`E JMP ${H(AtmelContext.PC)} @${H(pcBefore)} SP=${sp}`);
				else if (op === 0x9508 || op === 0x9509) console.log(`E ${op === 0x9508 ? 'RET' : 'RETI'} @${H(pcBefore)} SP=${sp}`);
				else if (op === 0x9401) console.log(`E IJMP @${H(pcBefore)} SP=${sp} target=${H(AtmelContext.PC)}`);
				prevPc = AtmelContext.PC;
			}
			const sp = AtmelContext.SP.get();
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
		`v16=${frameVec.get(0x16) || 0} v20=${frameVec.get(0x20) || 0}`);
}
console.log('landing PC histogram: ' +
	[...vecSeen.entries()].sort((a, b) => b[1] - a[1]).slice(0, 8)
		.map(([pc, n]) => `0x${hexOf(pc)}=${n}`).join(' '));
