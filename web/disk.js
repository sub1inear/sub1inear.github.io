// The disk behind /home: a block of memory that v86 treats as a hard drive.
// After each save the kernel says so, and the parts that changed go to the
// browser's IndexedDB in one transaction, so it holds a complete save or the
// one before.
const CHUNK = 1 << 16, SIZE = 64 << 20;

export class Disk {
  constructor(buffer = new ArrayBuffer(SIZE)) {
    this.buffer = buffer;
    this.byteLength = buffer.byteLength;
    this.dirty = new Set();
  }
  // What v86 asks of a drive.
  load() { this.onload?.({ buffer: this.buffer }); }
  get(at, length, done) { done(new Uint8Array(this.buffer, at, length)); }
  get_from_cache(at, length) { return new Uint8Array(this.buffer, at, length); }
  get_and_cache(at, length, done) { this.get(at, length, done); }
  set(at, data, done) {
    new Uint8Array(this.buffer, at, data.byteLength).set(data);
    for (let c = Math.floor(at / CHUNK); c * CHUNK < at + data.byteLength; c++) this.dirty.add(c);
    done();
  }
  get_buffer(done) { done(this.buffer); }
  get_state() { return []; }
  set_state() {}
}

const finished = request => new Promise((yes, no) => { request.onsuccess = () => yes(request.result); request.onerror = () => no(request.error); });

// Opens the visitor's disk. saved(): call after each save of the kernel.
// note: why changes will not be kept, if they will not.
// inside: this page is shown within itself, and leaves the disk to the outer one.
export async function openDisk(inside) {
  const disk = new Disk();
  let db, note = "";
  try {
    // Two tabs writing one disk would ruin it, so only the first one may.
    const mine = !inside && (!navigator.locks || await new Promise(answer =>
      navigator.locks.request("sub1inear-disk", { ifAvailable: true }, lock => {
        answer(!!lock);
        return lock && new Promise(() => {}); // held until the tab closes
      })));
    const request = indexedDB.open("sub1inear", 1);
    request.onupgradeneeded = () => request.result.createObjectStore("disk");
    db = await finished(request);
    const store = db.transaction("disk").objectStore("disk");
    const [keys, chunks] = await Promise.all([finished(store.getAllKeys()), finished(store.getAll())]);
    keys.forEach((c, i) => new Uint8Array(disk.buffer, c * CHUNK, CHUNK).set(chunks[i]));
    if (!mine) {
      db = null;
      note = inside ? "You are inside the site inside the site. Changes here are not kept." : "Open in another tab too: changes here are not kept.";
    }
  } catch (error) {
    console.warn(error);
    db = null;
    note = "This browser does not allow storage: changes are not kept.";
  }
  const saved = () => {
    const chunks = [...disk.dirty];
    disk.dirty.clear();
    if (!db || !chunks.length) return;
    const transaction = db.transaction("disk", "readwrite"), store = transaction.objectStore("disk");
    for (const c of chunks) store.put(new Uint8Array(disk.buffer.slice(c * CHUNK, (c + 1) * CHUNK)), c);
    transaction.onabort = () => { // most likely out of space
      console.warn(transaction.error);
      chunks.forEach(c => disk.dirty.add(c));
    };
  };
  return { disk, saved, note };
}
