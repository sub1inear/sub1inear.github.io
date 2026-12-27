// Boots the built image in v86 without a browser and drives it like a user.
//   node tools/test.mjs [scenario...] [--shots DIR]
// Scenarios run in parallel, each on its own machine. Exit code 1 on failure.
import { readFileSync, writeFileSync, mkdirSync } from "node:fs";
import { deflateSync, crc32 } from "node:zlib";
import { fileURLToPath } from "node:url";
import { fork } from "node:child_process";

const root = new URL("..", import.meta.url), at = p => fileURLToPath(new URL(p, root));
const args = process.argv.slice(2), si = args.indexOf("--shots");
const shots = si >= 0 ? args.splice(si, 2)[1] : null;
const sleep = ms => new Promise(r => setTimeout(r, ms));
const buffer = p => { const b = readFileSync(at(p)); return b.buffer.slice(b.byteOffset, b.byteOffset + b.length); };

async function machine(name, w = 1280, h = 720, disk) {
  const { V86 } = await import(new URL("web/vendor/libv86.mjs", root));
  const image = buffer("build/sub1inear.img"), v = new DataView(image);
  v.setUint16(428, w, true);
  v.setUint16(430, h, true);
  const vm = new V86({
    wasm_path: at("web/vendor/v86.wasm"), bios: { buffer: buffer("web/vendor/seabios.bin") },
    vga_bios: { buffer: buffer("web/vendor/vgabios.bin") }, hda: { buffer: image }, ...(disk && { hdb: disk }),
    memory_size: 512 << 20, vga_memory_size: 64 << 20, disable_mouse: true, disable_speaker: true,
    fastboot: true, autostart: true,
  });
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

async function commands(name, part) {
  const m = await machine(name);
  await m.ready();
  const cases = [
    ["pwd", "/home/sub1inear"], ["echo hi there", "hi there"], ["cat README | head -n 1", "Welcome"],
    ["ls blog | wc", "7"], ["echo a; echo b", "a\nb"], ["ls nope && echo no; echo yes", "yes"],
    ["mkdir d; echo one > d/f; echo two >> d/f; cat d/f", "one\ntwo"], ["mkdir e; echo one > e/f; cp e/f e/g; mv e/g h; cat h", "one"],
    ["mkdir x; touch x/y; echo > h; rm -r x; ls | grep h", "h"], ["echo 'c' > l; echo a >> l; echo b >> l; sort l", "a\nb\nc"],
    ["grep -i RIFT about.md | wc", "0"], ["uname -a", "o(n)"], ["stat /proc/version", "bytes"],
    ["cat /proc/meminfo", "MemTotal"], ["date", "20"], ["ps", "wm"], ["log | tail -n 1", "Add readme"],
  ];
  for (const [cmd, want] of cases.filter((_, i) => i % 6 === part)) { // a script, so that redirection covers the whole line
    await m.type(`echo '${cmd.replaceAll("'", '"')}' > /tmp/s\n`);
    has(await m.sh("sh /tmp/s"), want);
  }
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
    await m.until("last log line", () => /shell: .*\n/.test(m.log));
    const logged = Date.now();
    await sleep(450);
    m.shot("log");
    await m.until("desktop", () => m.sent.includes("ready"));
    ok(Date.now() - logged > 500, "the log stays up for a moment");
    console.log(`    desktop after ${Date.now() - start} ms`);
    ok(!m.log.includes("BUG"), "command table is sorted");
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
  shell1: () => commands("shell1", 0),
  shell2: () => commands("shell2", 1),
  shell3: () => commands("shell3", 2),
  shell4: () => commands("shell4", 3),
  shell5: () => commands("shell5", 4),
  shell6: () => commands("shell6", 5),
  async kernel() { // processes, memory protection, signals, pipes and files
    const m = await machine("kernel");
    await m.ready();
    const mark = m.sent.length;
    await m.type("ktest > /tmp/k\nhost /tmp/k\n");
    await m.until("kernel tests", () => m.sent.length > mark, 60000);
    ok(m.sent[mark] === "file ok", m.sent[mark]);
    const second = m.sent.length;
    await m.type("ctest > /tmp/c\nhost /tmp/c\n");
    await m.until("C library tests", () => m.sent.length > second, 60000);
    ok(m.sent[second] === "file ok", m.sent[second]);
    await m.type("ktest 7 && echo bad > /tmp/x || true\n"); // a second run, with another exit code
    ok(!m.log.includes("panic"), "no panic");
  },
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
  async editor() {
    const m = await machine("editor");
    await m.ready();
    m.host("edit notes.txt");
    await sleep(200);
    await m.type("hello from the editor\nsecond line");
    await m.scan(0x1d, 0x1f, 0x9f, 0x9d);
    m.shot("editor");
    m.host("open term");
    await sleep(300);
    has(await m.sh("cat notes.txt"), "hello from the editor\nsecond line");
    ok(!m.log.includes("panic"), "no panic");
  },
  windows1: () => windows("windows1", ["projects", "timeline", "search"]),
  windows2: () => windows("windows2", ["rift", "dungeon", "monitor"]),
  async browser() { // this test plays the part of the web page
    const m = await machine("browser");
    await m.ready();
    const asked = () => m.sent.filter(s => s.startsWith("web ")).at(-1)?.match(/^web (\d+) (\d+) (.*)$/) ?? [];
    const answer = async text => {
      const bytes = new TextEncoder().encode(text);
      m.vm.write_memory(bytes, +asked()[1]);
      m.host("browse --doc " + bytes.length);
      await sleep(150);
    };
    m.host("open browser");
    await sleep(300);
    m.shot("home");
    await m.type("hi & bye\n");
    await m.until("search", () => asked()[3] === "https://en.wikipedia.org/w/index.php?search=hi%20%26%20bye");
    await answer("# Results\n\n[First](https://en.wikipedia.org/wiki/First)\n" + "Some words on a line.\n".repeat(3000));
    m.shot("doc");
    await m.click(300, 250); // somewhere on the page, not on a link
    for (let y = 160; y < 400 && asked()[3].includes("search="); y += 8) await m.click(340, y); // find the link
    ok(asked()[3] === "https://en.wikipedia.org/wiki/First", "a link was followed");
    m.host("browse example.com");
    await m.until("address", () => asked()[3] === "https://example.com");
    m.host("browse --frame");
    const embed = () => m.sent.filter(s => /^embed web\d /.test(s)).at(-1);
    await m.until("frame", () => /^embed web\d \d+ \d+ \d+ \d+$/.test(embed()));
    m.shot("frame");
    m.host("open about");
    await m.until("frame hidden", () => /hide$/.test(embed()));
    m.host("browse http://a.b/c");
    await m.until("frame closed", () => /close$/.test(embed()));
    ok(asked()[3] === "https://a.b/c", "http becomes https");
    await answer("x".repeat(262143)); // as long as the buffer allows
    m.host("browse --back");
    await m.until("back", () => asked()[3] === "https://example.com");
    m.host("browse --doc 999999999"); // nonsense must not hurt
    await sleep(200);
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
  const passed = await Promise.all(names.map(n => new Promise(done => {
    const child = fork(fileURLToPath(import.meta.url), ["--one", n, ...(shots ? ["--shots", shots] : [])]);
    child.on("message", ({ pass, text }) => { console.log(text); child.kill(); done(pass); });
    child.on("exit", () => done(false));
  })));
  process.exitCode = passed.every(Boolean) ? 0 : 1;
}
