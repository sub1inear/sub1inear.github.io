// Boots the built image in v86 without a browser and drives it like a user.
//   node tools/test.mjs [scenario...] [--shots DIR]
// Scenarios run in parallel, each on its own machine. Exit code 1 on failure.
import { readFileSync, writeFileSync, mkdirSync } from "node:fs";
import { deflateSync, crc32 } from "node:zlib";
import { fileURLToPath } from "node:url";
import { fork } from "node:child_process";
import { availableParallelism } from "node:os";

const root = new URL("..", import.meta.url), at = p => fileURLToPath(new URL(p, root));
const args = process.argv.slice(2), si = args.indexOf("--shots");
const shots = si >= 0 ? args.splice(si, 2)[1] : null;
const sleep = ms => new Promise(r => setTimeout(r, ms));
const buffer = p => { const b = readFileSync(at(p)); return b.buffer.slice(b.byteOffset, b.byteOffset + b.length); };

// The internet, as far as the tests are concerned: a name server and a web site.
globalThis.fetch = async (url, { body: q } = {}) => {
  if (!String(url).endsWith("/dns-query")) throw new Error("the tests stay offline: " + url);
  const known = Buffer.from(q).includes("example") || Buffer.from(q).includes("forbidden");
  const a = known ? [0xc0, 12, 0, 1, 0, 1, 0, 0, 1, 0, 0, 4, 10, 1, 2, 3] : [];
  return new Response(new Uint8Array([q[0], q[1], 0x81, known ? 0x80 : 0x83, 0, 1, 0, +known, 0, 0, 0, 0, ...q.slice(12), ...a]));
};
const website = async url => {
  if (url.includes("forbidden")) throw new TypeError("Failed to fetch");
  if (url.endsWith("/missing")) return new Response("no", { status: 404, statusText: "Not Found" });
  return new Response(url.endsWith("/large") ? "x".repeat(300000) : `page ${url}\n`);
};

async function machine(name, w = 1280, h = 720, disk, ip = "192.168.86.100") {
  const { V86 } = await import(new URL("web/vendor/libv86.mjs", root));
  const image = buffer("build/sub1inear.img"), v = new DataView(image);
  v.setUint16(428, w, true);
  v.setUint16(430, h, true);
  const vm = new V86({
    wasm_path: at("web/vendor/v86.wasm"), bios: { buffer: buffer("web/vendor/seabios.bin") },
    vga_bios: { buffer: buffer("web/vendor/vgabios.bin") }, hda: { buffer: image }, ...(disk && { hdb: disk }),
    memory_size: 512 << 20, vga_memory_size: 64 << 20, disable_mouse: true, disable_speaker: true,
    net_device: { relay_url: "fetch", dns_method: "doh", vm_ip: ip }, fastboot: true, autostart: true,
  });
  vm.add_listener("emulator-loaded", () => vm.network_adapter.fetch = website);
  const m = { vm, log: "", sent: [], saves: 0, t0: Date.now() };
  let msg = null;
  vm.add_listener("serial0-output-byte", b => {
    if (b === 2) msg = "";
    else if (b === 3 && msg !== null) { msg === "saved " ? m.saves++ : m.sent.push(msg.trim()); msg = null; }
    else if (msg !== null) msg += String.fromCharCode(b);
    else m.log += String.fromCharCode(b);
  });
  m.until = async (what, test, ms = 30000) => {
    for (const end = Date.now() + ms; Date.now() < end; await sleep(20)) if (test()) return;
    throw new Error(`timed out waiting for ${what}\n${m.log}`);
  };
  const send = bytes => bytes.forEach(b => vm.bus.send("serial0-input", b & 255));
  m.mouse = (x, y, buttons = 0, wheel = 0) => send([0xf1, x, x >> 8, y, y >> 8, buttons, wheel]);
  m.click = async (x, y) => { m.mouse(x, y); await sleep(60); m.mouse(x, y, 1); await sleep(60); m.mouse(x, y); await sleep(120); };
  m.host = text => send([0xf2, text.length, ...Buffer.from(text)]);
  m.type = async text => { for (const c of text) { vm.keyboard_send_text(c); await sleep(12); } await sleep(150); };
  m.scan = async (...codes) => { vm.keyboard_send_scancodes(codes); await sleep(60); };
  m.pixels = () => Buffer.from(vm.v86.cpu.devices.vga.svga_memory.buffer, vm.v86.cpu.devices.vga.svga_memory.byteOffset, w * h * 4);
  m.shot = label => {
    if (!shots) return;
    mkdirSync(shots, { recursive: true });
    const src = m.pixels(), raw = Buffer.alloc((w * 3 + 1) * h);
    for (let y = 0, o = 0; y < h; y++) {
      o++;
      for (let x = 0; x < w; x++) { const i = (y * w + x) * 4; raw[o++] = src[i + 2]; raw[o++] = src[i + 1]; raw[o++] = src[i]; }
    }
    const chunk = (type, data) => {
      const body = Buffer.concat([Buffer.from(type), data]), len = Buffer.alloc(4), crc = Buffer.alloc(4);
      len.writeUInt32BE(data.length);
      crc.writeUInt32BE(crc32(body));
      return Buffer.concat([len, body, crc]);
    };
    const head = Buffer.alloc(13);
    head.writeUInt32BE(w, 0); head.writeUInt32BE(h, 4); head[8] = 8; head[9] = 2;
    writeFileSync(`${shots}/${name}-${label}.png`, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
      chunk("IHDR", head), chunk("IDAT", deflateSync(raw, { level: 3 })), chunk("IEND", Buffer.alloc(0))]));
  };
  m.size = (nw, nh) => { w = nw; h = nh; };
  m.ready = async () => {
    await m.until("desktop", () => m.sent.includes("ready"));
    await sleep(500);
  };
  // Runs a shell command and returns its output, by way of a file the kernel log can't confuse.
  m.sh = async cmd => {
    const file = "/tmp/t";
    await m.type(`${cmd} > ${file}\n`);
    return m.readFile(file);
  };
  m.readFile = async path => {
    const mark = m.sent.length;
    await m.type(`host ${path}\n`);
    await m.until(`contents of ${path}`, () => m.sent.length > mark);
    return m.sent[mark].replace(/^file ?/, "");
  };
  return m;
}
const ok = (cond, what) => { if (!cond) throw new Error("failed: " + what); };
const has = (text, part) => ok(text.includes(part), `expected ${JSON.stringify(part)} in ${JSON.stringify(text.slice(0, 300))}`);

async function listen(name) { // a machine with us as its speaker
  const m = await machine(name), bus = m.vm.bus;
  const ear = { rate: 0, on: false, heard: [[], []] };
  let start = 0, total = 0;
  bus.register("dac-tell-sampling-rate", r => ear.rate = r);
  bus.register("dac-enable", () => { ear.on = true; start = Date.now(); total = 0; });
  bus.register("dac-disable", () => ear.on = false);
  bus.register("dac-send-data", ([l, r]) => { total += l.length; ear.heard[0].push(...l); ear.heard[1].push(...r); });
  const pump = () => { // as the page does: ask for one more block when little is left
    if (ear.on && total - (Date.now() - start) * ear.rate / 1000 < 1024) bus.send("dac-request-data");
    setTimeout(pump, 1);
  };
  pump();
  ear.silence = async () => { await m.until("silence", () => !ear.on, 15000); const h = ear.heard; ear.heard = [[], []]; return h; };
  await m.ready();
  m.mouse(5, 5);
  return [m, ear];
}
const loud = a => Math.sqrt(a.reduce((s, v) => s + v * v, 0) / Math.max(a.length, 1));

async function script(name, command, ms = 40000) { // runs a test inside the OS; it says "ok" or what broke
  const m = await machine(name);
  await m.ready();
  m.mouse(5, 5); // there is a page around us
  const mark = m.sent.length;
  await m.type(`${command} > /tmp/r 2>&1; host /tmp/r\n`);
  await m.until(command, () => m.sent.length > mark, ms);
  ok(/^file ok( \d+)?$/.test(m.sent[mark]), m.sent[mark]);
  ok(!m.log.includes("panic"), "no panic");
}

async function windows(name, apps) { // every app opens and survives use
  const m = await machine(name);
  await m.ready();
  for (const app of apps) {
    m.host("open " + app);
    await sleep(app === "search" ? 3500 : app === "dungeon" ? 2500 : 900);
    m.shot(app);
  }
  ok(!m.log.includes("panic"), "no panic");
}

const scenarios = {
  async boot() { // the kernel log, the desktop, then live display changes
    const start = Date.now(), m = await machine("boot");
    await m.until("last log line", () => /ps2: .*\n/.test(m.log));
    const logged = Date.now();
    await sleep(450);
    m.shot("log");
    await m.until("desktop", () => m.sent.includes("ready"));
    ok(Date.now() - logged > 500, "the log stays up for a moment");
    console.log(`    desktop after ${Date.now() - start} ms`);
    m.host("open rift"); // embedded content follows in real pixels
    for (const [w, h, scale] of [[3840, 2160, 200], [1168, 2532, 300], [3840, 2880, 250], [2560, 1440, 200], [1920, 1080, 125], [1600, 900, 150], [480, 1000, 100], [2560, 1600, 175], [1280, 720, 100]]) {
      m.host(`display ${w} ${h} ${scale}`);
      const want = `${w}x${h} at ${scale}%`, asked = Date.now();
      while (!m.sent.some(s => s.startsWith("file") && s.includes(want))) { // applied by another task
        ok(Date.now() - asked < 10000, `display did not change to ${want}`);
        m.host("display > /tmp/d; host /tmp/d");
        await sleep(100);
      }
      await sleep(200); // let it draw
      m.size(w, h);
      m.shot(`${w}x${h}-${scale}`);
    }
    // Asking for more than the adapter can do must settle on what it granted.
    m.host("display 5000 4000 200");
    await sleep(400);
    await m.until("clamped size", () => {
      m.host("display > /tmp/d; host /tmp/d");
      return m.sent.some(s => s.includes("3840x2880 at 200%"));
    });
    ok(!m.log.includes("panic"), "no panic");
  },
  kernel: () => script("kernel", "ktest"), // processes, protection, signals, pipes, files
  library: () => script("library", "ctest"),
  shell: () => script("shell", "sh /usr/share/tests/sh.sh"),
  async network() {
    await script("network", "sh /usr/share/tests/net.sh", 60000);
  },
  async sound() { // what programs play is what comes out
    const [m, ear] = await listen("sound");
    const pitch = a => { // how strong each frequency is
      let best = 0, at = 0;
      const n = Math.min(a.length, 16384), from = a.length - n >> 1;
      for (let f = 100; f < 2000; f += 2) {
        const c = 2 * Math.cos(2 * Math.PI * f / ear.rate);
        let p = 0, q = 0;
        for (let i = 0; i < n; i++) { const t = a[from + i] + c * p - q; q = p; p = t; }
        const power = p * p + q * q - c * p * q;
        if (power > best) best = power, at = f;
      }
      return at;
    };
    const near = (a, b, what) => ok(Math.abs(a - b) <= 4, `${what}: ${a} Hz, not ${b}`);
    ok(m.log.includes("sound: sb16"), "the card is found");
    await m.type("printf 'tempo 60\\nvoice a sine 60\\na: a4*2\\n' > a.tune; printf 'tempo 60\\nvoice a sine 60\\na: e5*2\\n' > e.tune\n");
    await m.type("volume 100; play a.tune\n");
    await m.until("sound", () => ear.on);
    const a = await ear.silence();
    ok(ear.rate === 44100, `rate ${ear.rate}`);
    near(pitch(a[0]), 440, "a tune");
    ok(a[0].filter(v => Math.abs(v) > 0.005).length > ear.rate * 1.7, `it lasts ${a[0].length / ear.rate} s`);
    await m.type("volume 50; play a.tune\n");
    await m.until("sound", () => ear.on);
    const quiet = loud((await ear.silence())[0]) / loud(a[0]);
    ok(quiet > 0.2 && quiet < 0.3, `half volume is ${quiet} as loud`);
    await m.type("volume 100; play -o a.wav a.tune; play a.wav & play e.tune; wait\n"); // both at once
    await m.until("sound", () => ear.on);
    const both = (await ear.silence())[0], n = 32768, from = both.length - n >> 1; // the middle, where both are heard
    const strength = f => {
      let c = 0, s = 0;
      for (let i = 0; i < n; i++) {
        const v = both[from + i] * (1 - Math.cos(2 * Math.PI * i / n)), at = 2 * Math.PI * f * i / ear.rate;
        c += v * Math.cos(at), s += v * Math.sin(at);
      }
      return Math.hypot(c, s) / n;
    };
    ok(strength(440) > 10 * strength(550) && strength(659.26) > 10 * strength(550), `mixed: ${[440, 550, 659.26].map(strength)}`);
    await m.type("cc -run /usr/share/tests/wav.c b.wav; play b.wav\n");
    await m.until("sound", () => ear.on);
    const wav = await ear.silence();
    near(pitch(wav[0]), 1000, "a WAV file");
    ok(loud(wav[0]) > 0.3 && loud(wav[1]) < 0.001, "left and right");
    ok(!m.log.includes("panic"), "no panic");
  },
  async music() { // the tunes, and the app that plays them
    const [m, ear] = await listen("music");
    const mark = m.sent.length; // everything in ~/Music makes sense to it
    await m.type("(for f in ~/Music/* /usr/share/sounds/*; do play -o /tmp/x.wav \"$f\" > /dev/null || echo bad; done; echo x > bad.tune; play bad.tune) > /tmp/r 2>&1; host /tmp/r\n");
    await m.until("the tunes", () => m.sent.length > mark, 40000);
    ok(m.sent[mark] === "file play: bad.tune: line 1 makes no sense", m.sent[mark]);
    m.host("music"); // the app: play, pause, go on
    await sleep(500);
    await m.type(" ");
    await m.until("music", () => ear.on);
    await sleep(1500);
    m.shot("music");
    ok(loud(ear.heard[0].slice(-20000)) > 0.02, "the app plays");
    await m.type(" ");
    await ear.silence();
    await sleep(500);
    ok(!ear.on, "paused");
    await m.type(" ");
    await m.until("music again", () => ear.on, 5000);
    await m.scan(0x01, 0x81);
    await ear.silence();
    m.host("settings");
    await sleep(300);
    await m.scan(0xe0, 0x50, 0xe0, 0xd0);
    await m.scan(0xe0, 0x50, 0xe0, 0xd0);
    await sleep(300);
    m.shot("settings");
    ok(!m.log.includes("panic"), "no panic");
  },
  async cable() { // two machines on a bad cable: every tenth packet gets lost
    const [a, b] = await Promise.all([machine("cable-a"), machine("cable-b", 1280, 720, undefined, "192.168.86.101")]);
    let seed = 7, lost = 0, passed = 0;
    const connect = (from, to) => {
      const router = from.vm.network_adapter, send = router.send.bind(router);
      router.send = frame => {
        const toRouter = Buffer.from(frame.subarray(0, 6)).equals(Buffer.from(router.router_mac)), all = frame[0] === 255;
        if (toRouter || all) send(frame);
        if (toRouter) return;
        seed = (seed * 1103515245 + 12345) & 0x7fffffff;
        if ((seed >> 16) % 10 === 0) { lost++; return; }
        passed++;
        const copy = frame.slice();
        setTimeout(() => to.vm.network_adapter.receive(copy), 1);
      };
    };
    await Promise.all([a.ready(), b.ready()]);
    connect(a, b);
    connect(b, a);
    has(await a.sh("net"), "192.168.86.100");
    has(await b.sh("net"), "192.168.86.101");
    await a.type("cat /bin/cc > big; nc -l 7000 < big > got; cmp big got && echo same > r\n");
    await sleep(1000);
    await b.type("cat /bin/cc > big; nc 192.168.86.100 7000 < big > got; cmp big got && echo same > /tmp/t; host /tmp/t\n");
    await b.until("the transfer", () => b.sent.some(s => s.startsWith("file same")), 50000);
    for (let i = 0; i < 20 && !(await a.sh("cat r")).includes("same"); i++) await sleep(500); // its last packets may be late
    ok(lost > 10, `${lost} packets lost, ${passed} arrived`);
    has(await a.sh("cat r"), "same");
  },
  tools: () => script("tools", "sh /usr/share/tests/tools.sh"),
  compiler: () => script("compiler", "sh /usr/share/tests/cc.sh"), // the C language, and cc compiling itself
  async disk() { // /home survives reboots, half-finished saves and a full disk
    const { Disk } = await import(new URL("web/disk.js", root));
    const disk = new Disk(new ArrayBuffer(4 << 20)), m = await machine("disk", 1280, 720, disk);
    const boot = async () => { m.sent.length = 0; m.log = ""; m.host("reboot"); await m.until("reboot", () => m.sent.includes("ready")); await sleep(300); };
    const ask = async cmd => {
      const mark = m.sent.length;
      m.host(cmd + " > /tmp/p; host /tmp/p");
      await m.until(cmd, () => m.sent.length > mark);
      return m.sent[mark].replace(/^file ?/, "");
    };
    const save = async () => { const n = m.saves; await m.until("save", () => m.saves > n); };
    await m.ready();
    await sleep(1500);
    ok(m.saves === 0, "booting changes nothing");
    m.host("mkdir d; echo one > d/f; echo changed > about.md; rm README; mv projects mine");
    await save();
    await boot();
    ok(await ask("cat d/f about.md") === "one\nchanged", "files are back");
    const names = (await ask("ls")).split("\n");
    ok(!names.includes("README") && !names.includes("projects/") && names.includes("mine/") && names.includes("blog/"), "removals and moves are kept: " + names);
    has(await ask("cat mine/04-rift.md"), "Rift");
    // The newest header is damaged: the save before it must still be there.
    m.host("echo two > d/f; sync");
    await save();
    const v = new DataView(disk.buffer), newest = v.getUint32(8, true) > v.getUint32(4096 + 8, true) ? 0 : 4096;
    v.setUint8(newest + 100, v.getUint8(newest + 100) ^ 1);
    await boot();
    has(await ask("cat about.md"), "changed");
    ok(await ask("cat d/f") === "one", "the save before the damaged one");
    // Fill it up, make room, and save again.
    m.host("cat /bin/ktest /bin/ktest /bin/ktest /bin/ktest /bin/ktest > a; cat a a a a a > b; sync");
    for (const c of "cdefghijk") m.host(`cat b b > ${c}; sync`);
    await sleep(1500);
    m.host("rm b c d e f g h i j k; echo last > z; sync");
    await save();
    await sleep(1500);
    await boot();
    ok(await ask("cat z") === "last", "saving works again after a full disk");
    // Starting over
    m.host("reset --all");
    m.sent.length = 0;
    await m.until("reboot", () => m.sent.includes("ready"));
    has(await ask("cat README"), "Welcome");
    ok(!(await ask("ls")).includes("mine"), "everything is as new");
    ok(!m.log.includes("panic"), "no panic");
    new Uint8Array(disk.buffer).fill(7); // a disk that belongs to someone else
    await boot();
    has(m.log, "left alone");
    ok(new Uint8Array(disk.buffer).every(b => b === 7), "a foreign disk is not touched");
  },
  async terminal() { // editing, completion, history and scripts, by keyboard
    const m = await machine("terminal");
    await m.ready();
    await m.type("clear\nls -l\nnosuchcommand\ntree projects\n");
    m.shot("terminal");
    await m.type("help\n");
    m.shot("help");
    // Tab completion and history
    await m.type("clear\ncat ab");
    await m.scan(0x0f, 0x8f);
    await m.type("> /tmp/t\n");
    has(await m.readFile("/tmp/t"), "Building things close to the metal");
    await m.scan(0xe0, 0x48, 0xe0, 0xc8);
    await sleep(100);
    m.shot("complete");
    await m.scan(0x1d, 0x2e, 0xae, 0x9d);
    await m.type("sh demo.sh\n");
    await sleep(2500);
    m.shot("demo");
    await m.type("clear\nneofetch\n");
    m.shot("neofetch");
  },
  async reading() {
    const m = await machine("reading");
    await m.ready();
    m.host("open blog making-of-rift-part-1");
    await sleep(500);
    m.shot("blog");
    for (let i = 0; i < 12; i++) { m.mouse(800, 400, 0, 3); await sleep(40); }
    await sleep(200);
    m.shot("blog-scrolled");
    ok(!m.log.includes("panic"), "no panic");
  },
  async editor() { // selection, undo, search, and the clipboard they share with the terminal
    const m = await machine("editor");
    await m.ready();
    const ctrl = async code => { await m.scan(0x1d, code, code | 0x80, 0x9d); await sleep(60); };
    const shift = async code => { await m.scan(0x2a, 0xe0, code, 0xe0, code | 0x80, 0xaa); await sleep(30); };
    const [A, C, F, S, V, X, Y, Z] = [0x1e, 0x2e, 0x21, 0x1f, 0x2f, 0x2d, 0x15, 0x2c];
    const saved = async () => { await ctrl(S); const k = m.sent.length; m.host("host notes.txt"); await m.until("notes", () => m.sent.length > k); return m.sent[k].slice(5); };
    m.host("edit notes.txt");
    await sleep(200);
    await m.type("hello from the editor\n    second line");
    ok(await saved() === "hello from the editor\n    second line", "typed and saved");
    await m.type("\nthird"); // indented like the line above
    await shift(0x47); // up to the start of the word
    await ctrl(X);
    await ctrl(V); await ctrl(V);
    ok(await saved() === "hello from the editor\n    second line\n    thirdthird", "cut and paste");
    await ctrl(Z); await ctrl(Z); await ctrl(Y);
    ok(await saved() === "hello from the editor\n    second line\n    third", "undo and redo");
    await ctrl(F);
    await m.type("FROM\n");
    await m.scan(0x01, 0x81);
    m.shot("editor");
    await m.type("to");
    ok(await saved() === "hello to the editor\n    second line\n    third", "search and replace");
    await ctrl(A); await ctrl(C);
    ok(m.sent.includes("copy hello to the editor\n    second line\n    third"), "the page hears of it");
    const [, at] = m.sent.find(s => s.startsWith("mailbox ")).split(" ").map(Number);
    m.vm.write_memory(new TextEncoder().encode("echo from outside > /tmp/o"), at);
    m.host("open term");
    await sleep(400);
    m.host("clipboard 26"); // pasted by the page
    await sleep(200);
    await m.type("; cat /tmp/o\n");
    ok(await m.readFile("/tmp/o") === "from outside", "pasted into the terminal");
    m.host("edit 'it is.c'");
    await sleep(300);
    await m.type('int puts(const char *);\nint main(void) { return puts("built here") < 0; }\n');
    await m.scan(0x3f, 0xbf); // F5 saves, compiles and runs it
    await sleep(1500);
    m.shot("run");
    m.host("ls > /tmp/l");
    await sleep(200);
    ok((await m.readFile("/tmp/l")).includes("it is.c"), "saved before it ran");
    ok(!m.log.includes("panic"), "no panic");
  },
  async apps() { // calculator, paint and the image viewer
    const m = await machine("apps");
    await m.ready();
    const ctrl = async code => { await m.scan(0x1d, code, code | 0x80, 0x9d); await sleep(60); };
    let last = "";
    const place = async app => { // where the new window is, by its orange tag; the one before had it until now
      const hits = [];
      await sleep(300);
      for (let tries = 0; tries < 20 && !hits.length; tries++, await sleep(200)) {
      const px = m.pixels();
      for (let y = 30; y < 700 && !hits.length; y++) for (let x = 90; x < 1200; x++) {
        const o = (y * 1280 + x) * 4;
        if (px.readUInt32LE(o) === 0xe87932 && px.readUInt32LE(o + 40) === 0xe87932 && px.readUInt32LE(o + 1280 * 4 * 17) === 0xe87932 && px.readUInt32LE(o - 4) === 0x2c2d30) { if (`${x},${y}` !== last) hits.push(x - 10, y + 23), last = `${x},${y}`; break; }
      }
      }
      if (!hits.length) m.shot("missing");
      ok(hits.length, app + " is in front");
      return hits;
    };
    m.host("calc");
    await place("calc");
    const copied = () => m.sent.filter(s => /^copy( |$)/.test(s)).at(-1);
    for (const [sum, answer] of [["2+3*4", "14"], ["(1+2)^10/3", "19683"], ["sqrt(2)", "1.41421356237"], ["0.1+0.2", "0.3"], ["sin(pi/2)+ln(e)", "2"], ["2^0.5", "1.41421356237"], ["1/3", "0.333333333333"], ["-2^2", "-4"], ["10^20", "1e20"], ["log(1000)", "3"], ["2(3)4", ""], ["1/0", ""], ["q", ""], ["((", ""], ["7", "7"]]) {
      await m.scan(0x01, 0x81);
      await m.type(sum);
      const before = m.sent.length;
      await ctrl(0x2e);
      await m.until("an answer to " + sum, () => m.sent.slice(before).some(s => s.startsWith("copy")), 5000).catch(e => { m.shot("missing"); throw e; });
      ok(copied().trim() === ("copy " + answer).trim(), `${sum} is ${answer}, not ${copied()}`);
    }
    m.shot("calc");
    m.host("paint");
    const [x, y] = await place("paint"), at = (a, b) => [x + 92 + 74 + a, y + 70 + b]; // the canvas starts there
    const drag = async (from, to) => { m.mouse(...from); await sleep(30); m.mouse(...from, 1); await sleep(30); for (let i = 1; i <= 6; i++) { m.mouse(...from.map((v, k) => v + (to[k] - v) * i / 6 | 0), 1); await sleep(30); } m.mouse(...to); await sleep(60); };
    const pick = async (i) => m.click(x + 40, y + 16 + i * 26);
    await pick(4); await drag(at(40, 40), at(200, 160)); // an oval
    await m.click(x + 8 + 10, y + 12 + 7 * 26 + 26 * 2 + 10); // green
    await pick(5); await m.click(...at(120, 100)); // filled
    await pick(3); await drag(at(250, 50), at(380, 200)); // a box
    m.shot("paint");
    await ctrl(0x1f);
    await sleep(300);
    await m.type("art\n");
    await sleep(300);
    m.host("open Pictures/art.bmp");
    await place("view");
    m.shot("view");
    const px = m.pixels(), green = [];
    for (let o = 0; o < px.length; o += 4) if (px.readUInt32LE(o) === 0x3db74e) green.push(o);
    ok(green.length > 5000, "the drawing was saved and shown");
    m.host("echo 'wallpaper /home/sub1inear/Pictures/art.bmp' > .settings");
    await sleep(800);
    m.shot("wallpaper");
    m.host("printf BM123 > bad.bmp; open bad.bmp; open /usr/share/img/ardudemon");
    await sleep(500);
    m.shot("image");
    ok(!m.log.includes("panic"), "no panic");
  },
  windows1: () => windows("windows1", ["projects", "timeline", "search"]),
  windows2: () => windows("windows2", ["rift", "dungeon", "monitor"]),
  async browser() { // this test plays the part of the web page
    const m = await machine("browser");
    await m.ready();
    const asked = () => m.sent.filter(s => s.startsWith("web ")).at(-1)?.match(/^web (\d+) (\d+) (\d+) (.*)$/) ?? [];
    const answer = async text => {
      const bytes = new TextEncoder().encode(text);
      m.vm.write_memory(bytes, +asked()[2]);
      m.host(`browse --doc ${asked()[1]} ${bytes.length}`);
      await sleep(150);
    };
    const wants = url => m.until(url, () => asked()[4] === url, 5000);
    m.host("open browser");
    await sleep(300);
    m.shot("start");
    await m.type("hi & bye\n");
    await wants("os:search?q=hi%20%26%20bye");
    m.shot("loading");
    await answer("# hi & bye\n\n[First](https://en.wikipedia.org/wiki/First)\n*wikipedia.org*\n" + "Some words on a line.\n".repeat(3000));
    m.shot("results");
    await m.click(600, 400); // somewhere on the page, not on a link
    for (let y = 180; y < 460 && asked()[4].includes("search?"); y += 8) await m.click(340, y); // find the link
    ok(asked()[4] === "https://en.wikipedia.org/wiki/First", "a link was followed");
    await answer("# First\nAn article.\n");
    m.host("browse example.com"); // from outside: a tab of its own
    await wants("https://example.com");
    const site = asked()[1];
    m.host("browse --frame " + site);
    const embed = n => m.sent.filter(s => s.startsWith(`embed web${n} `)).at(-1);
    await m.until("frame", () => /^embed web\d+ \d+ \d+ \d+ \d+$/.test(embed(site)));
    m.shot("frame");
    const ctrl = async code => { await m.scan(0x1d, code, code | 0x80, 0x9d); await sleep(150); };
    await ctrl(0x14); // Ctrl-T: the site stays alive behind the new tab
    await m.until("frame hidden", () => /hide$/.test(embed(site)));
    await m.type("http://a.b/c\n");
    await wants("https://a.b/c");
    m.host(`browse --blocked ${asked()[1]} 0`);
    await sleep(200);
    m.shot("blocked");
    await ctrl(0x11); // Ctrl-W
    await m.until("frame shown again", () => /\d$/.test(embed(site)));
    m.host(`browse --blocked ${site} 1`); // a link inside it led nowhere
    await m.until("frame closed", () => /close$/.test(embed(site)));
    m.shot("left");
    m.host("browse c.d");
    await wants("https://c.d");
    await answer("x".repeat(262143)); // as long as the buffer allows
    m.host("browse --back " + asked()[1]); // nothing to go back to
    m.host(`browse --doc ${asked()[1]} 999999999`); // nonsense must not hurt
    m.host("browse --doc 12345 5");
    for (const name of ["new-year", "halloween", "christmas"]) {
      await ctrl(0x14);
      await m.type(`os:doodle/${name}\n`);
      await sleep(700);
      m.shot(name);
    }
    m.host("settings");
    await sleep(200);
    await m.scan(0xe0, 0x50, 0xe0, 0xd0, 0xe0, 0x50, 0xe0, 0xd0);
    await sleep(200);
    m.shot("settings");
    ok(!m.log.includes("panic"), "no panic");
  },
  async games() { // the page is told where Ardens belongs, and when to hide it
    const m = await machine("games");
    await m.ready();
    const last = id => m.sent.filter(s => s.startsWith("embed " + id)).at(-1);
    m.host("open rift");
    await m.until("rift placed", () => /^embed rift \d+ \d+ 640 320$/.test(last("rift")));
    m.host("open ardudemon");
    await m.until("rift hidden", () => last("rift") === "embed rift hide");
    const [, , x, y] = last("ardudemon").split(" ").map(Number);
    m.mouse(x + 200, y - 14); await sleep(60);
    m.mouse(x + 200, y - 14, 1); await sleep(60);
    m.mouse(x + 150, y + 6, 1); await sleep(60);
    m.mouse(x + 150, y + 6);
    await m.until("ardudemon moved", () => last("ardudemon") === `embed ardudemon ${x - 50} ${y + 20} 640 320`);
    m.host("open rift"); // focuses the window that is already there
    await m.until("rift back", () => /\d$/.test(last("rift")));
    m.host("ps > /tmp/p; host /tmp/p");
    await m.until("ps", () => m.sent.at(-1).startsWith("file"));
    const rifts = m.sent.at(-1).split("\n").filter(l => l.endsWith("rift"));
    ok(rifts.length === 1, "one rift window");
    for (const c of "abcdef") m.host(`echo ${c} >> /tmp/q`); // a burst arrives whole and in order
    m.host("host /tmp/q");
    await m.until("burst", () => m.sent.at(-1).startsWith("file a"));
    ok(m.sent.at(-1) === "file a\nb\nc\nd\ne\nf", "no command was lost");
    m.host("kill " + parseInt(rifts[0]));
    await m.until("rift closed", () => last("rift") === "embed rift close");
    m.shot("icons");
  },
  async jobs() { // the shell at the keyboard
    const m = await machine("jobs");
    await m.ready();
    const ctrl = async code => { await m.scan(0x1d, code, code | 0x80, 0x9d); await sleep(150); };
    const [C, D, R, Z] = [0x2e, 0x20, 0x13, 0x2c];
    const ask = async cmd => {
      const k = m.sent.length;
      await m.type(`${cmd} > /tmp/j 2>&1; host /tmp/j\n`);
      await m.until(cmd, () => m.sent.length > k, 8000);
      return m.sent[k].replace(/^file ?/, "");
    };
    ok(await ask("echo hi") === "hi", "the shell is ready");
    await m.type("sleep 100\n");
    await ctrl(Z);
    has(await ask("jobs"), "stopped  sleep 100");
    await m.type("fg\n");
    await ctrl(C);
    ok(await ask("echo $?; jobs") === "", "Ctrl-C ended it");
    await m.type("sleep 100 | cat &\n");
    has(await ask("jobs"), "running  sleep 100 | cat");
    await m.type("kill %1\n");
    await sleep(300);
    await m.type("\n");
    ok(await ask("jobs") === "", "the job is gone");
    await m.type("cat > /tmp/typed\nhello\n");
    await ctrl(D);
    ok(await ask("cat /tmp/typed") === "hello", "Ctrl-D ends the input");
    await ctrl(R);
    await m.type("typed\n"); // finds the last line with it and runs it
    await m.until("history search", () => m.sent.at(-1) === "file hello" && m.sent.length >= 7, 8000);
    await m.type("less about.md\n");
    m.shot("less");
    await m.type("Gq");
    await m.type("for i in 1 2; do\necho $i$i\ndone > /tmp/k; host /tmp/k\n");
    await m.until("a command over several lines", () => m.sent.at(-1) === "file 11\n22", 8000);
    await m.type("ls | gre");
    await m.scan(0x0f, 0x8f);
    m.shot("typing");
    await ctrl(C);
    ok(!m.log.includes("panic"), "no panic");
  },
  async leaks() {
    const m = await machine("leaks");
    await m.ready();
    const ask = async cmd => { // as the page would, without a terminal
      const mark = m.sent.length;
      m.host(cmd + " > /tmp/p; host /tmp/p");
      await m.until(cmd, () => m.sent.length > mark);
      return m.sent[mark];
    };
    const used = async () => parseInt((await ask("cat /proc/meminfo")).match(/MemUsed:\s+(\d+)/)[1]);
    const round = async () => {
      for (const app of ["about", "projects", "blog", "search", "rift", "dungeon", "monitor", "term"]) {
        m.host("open " + app);
        await sleep(200);
        const top = (await ask("ps")).trim().split("\n").at(-1); // the newest window is on top
        has(top, app);
        m.host("kill " + parseInt(top));
        await sleep(100);
      }
    };
    await round();
    const a = await used();
    await round();
    await round();
    const b = await used();
    ok(b - a < 64, `memory steady after opening and closing windows (${a} -> ${b} KiB)`);
  },
  async mouse() {
    const m = await machine("mouse");
    await m.ready();
    const orange = (x, y) => m.pixels().readUInt32LE((y * 1280 + x) * 4) === 0xe87932;
    m.mouse(900, 62); await sleep(60); // drag About by its title bar
    for (let i = 0; i <= 10; i++) { m.mouse(900 - i * 20, 62 + i * 10, 1); await sleep(20); }
    m.mouse(700, 162);
    await m.until("window to follow the pointer", () => orange(484, 156), 5000);
    m.shot("dragged");
    await m.click(486 - 14 + 580 - 70, 162); // minimize it
    await m.until("window to minimize", () => !orange(484, 156), 5000);
    await m.click(54, 280); // Blog icon
    await sleep(400);
    m.shot("icon");
    m.mouse(500, 150); m.shot("hover");
    // drag the window by its title, then resize from the corner
    m.host("open dungeon");
    await sleep(2500);
    m.shot("before-drag");
    m.host("open https://example.com/x");
    await m.until("link message", () => m.sent.includes("open https://example.com/x"));
    m.host("open file://etc");
    await sleep(100);
    m.shot("toast");
  },
  async desktop() { // icons are files; menus, dialogs, the file manager and settings
    const m = await machine("desktop");
    await m.ready();
    const ask = async cmd => {
      const k = m.sent.length;
      m.host(cmd + " > /tmp/p 2>&1; host /tmp/p");
      await m.until(cmd, () => m.sent.length > k);
      return m.sent[k].replace(/^file ?/, "");
    };
    const right = async (x, y) => { m.mouse(x, y); await sleep(60); m.mouse(x, y, 2); await sleep(60); m.mouse(x, y); await sleep(150); };
    const drag = async (x, y, tx, ty) => {
      m.mouse(x, y); await sleep(40);
      for (let i = 0; i <= 8; i++) { m.mouse(x + (tx - x) * i / 8 | 0, y + (ty - y) * i / 8 | 0, 1); await sleep(25); }
      m.mouse(tx, ty); await sleep(300);
    };
    const [icon, row] = [(c, r) => [54 + c * 88, 64 + r * 67], (y, i) => y + 17 + i * 26];
    await drag(...icon(0, 3), ...icon(3, 1)); // Blog to an empty place
    let layout = "";
    for (let i = 0; i < 20 && !layout.includes("Blog.app|3|1"); i++, await sleep(250)) layout = await ask("cat Desktop/.layout");
    has(layout, "Blog.app|3|1");
    ok(await ask("ps | grep -c blog") === "0", "dragging does not open");
    m.host("mkdir Desktop/stuff; echo hello > Desktop/note.txt");
    await sleep(500);
    m.shot("files");
    const at = async name => { const [, c, r] = (await ask(`grep '^${name}[|]' Desktop/.layout`)).split("|").map(Number); return icon(c, r); };
    await drag(...icon(2, 1), ...icon(4, 0)); // whatever sits there: nothing, so nothing happens
    await drag(...icon(0, 0), ...icon(4, 1)); // saves all places
    await drag(...await at("note.txt"), ...await at("stuff"));
    ok(await ask("cat Desktop/stuff/note.txt") === "hello", "dropped into the folder");
    await right(500, 250); // the menu of the desktop
    m.shot("menu");
    await m.click(520, row(250, 1)); // New folder
    await sleep(200);
    m.shot("dialog");
    await m.type("made here\n");
    has(await ask("ls Desktop"), "made here/");
    await right(...await (async () => { await drag(...icon(4, 1), ...icon(5, 1)); return at("made here"); })());
    m.shot("icon-menu");
    const [ix, iy] = await at("made here");
    await m.click(ix + 20, row(iy, 3) + 9 - 26); // Rename, after the line
    await sleep(200);
    await m.type("renamed\n");
    has(await ask("ls Desktop"), "renamed/");
    m.host("open Desktop");
    await sleep(500);
    m.shot("manager");
    await m.type("s\n\b"); // select stuff, enter it, and go up again
    m.host("settings");
    await sleep(400);
    m.shot("settings");
    m.host("printf 'clock 12\\nseconds on\\naccent Blue\\nwallpaper growth\\n' > .settings"); // as good as the app
    await m.until("the new color", () => m.pixels().includes(Buffer.from([0xdb, 0x8f, 0x4c, 0])), 5000);
    await sleep(300);
    m.shot("restyled");
    m.host("echo mine > Desktop/keep.txt; rm Desktop/Rift.app; reset --desktop");
    await sleep(1500);
    m.shot("reset");
    const after = await ask("{ cat keep.txt; ls Desktop | grep -c app; ls .settings 2>&1 | grep -c No; }");
    ok(after === "mine\n16\n1", "reset keeps files and brings icons back: " + after);
    ok(!m.log.includes("panic"), "no panic");
  },
  async phone() {
    const m = await machine("phone", 480, 1040);
    await m.ready();
    m.shot("about");
    m.host("open blog dungeon-generation");
    await sleep(500);
    m.shot("blog");
    m.host("open term");
    await sleep(300);
    await m.type("neofetch\n");
    m.shot("term");
    m.host("open rift");
    await sleep(500);
    m.shot("rift");
  },
  async crash() {
    const m = await machine("crash");
    await m.ready();
    await m.type("crash\n");
    await m.until("panic", () => m.log.includes("panic: vector 6"));
    await sleep(200);
    m.shot("panic");
    m.sent.length = 0;
    await m.scan(0x39, 0xb9);
    await m.until("reboot", () => m.sent.includes("reboot"));
    await m.until("second boot", () => m.log.split("sub1inear OS 1.0 i686").length === 3);
  },
};

// Each machine lives in a child process that reports back and is then stopped.
if (args[0] === "--one") {
  const name = args[1], t = Date.now();
  const report = (pass, text) => process.send({ pass, text: `${pass ? "ok  " : "FAIL"} ${name}${text}` });
  setTimeout(() => report(false, ": over 75 s"), 75000);
  try { await scenarios[name](); report(true, ` (${((Date.now() - t) / 1000).toFixed(1)}s)`); }
  catch (e) { report(false, `: ${e.message}`); }
} else {
  const names = args.length ? args : Object.keys(scenarios);
  const run = n => new Promise(done => {
    const child = fork(fileURLToPath(import.meta.url), ["--one", n, ...(shots ? ["--shots", shots] : [])]);
    child.on("message", ({ pass, text }) => { console.log(text); child.kill(); done(pass); });
    child.on("exit", () => done(false));
  });
  // Each machine keeps a core or two busy, and timing matters: a crowded computer fails good tests.
  const waiting = [...names], passed = [];
  const lane = async () => { while (waiting.length) passed.push(await run(waiting.pop())); };
  await Promise.all(Array.from({ length: Math.max(4, availableParallelism() * 0.6 | 0) }, lane));
  process.exitCode = passed.every(Boolean) ? 0 : 1;
}
