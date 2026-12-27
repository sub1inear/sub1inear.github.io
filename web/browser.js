// The network half of the OS's web browser. Wikipedia has an open API, so its
// articles are turned into the kernel's own document format and drawn there.
// Search results are too. Any other site is shown live, if that site allows it.
const GLYPHS = "²√→←↑↓✓✗•·–—‘’“”…█▌░▒▓─│┌┐└┘├┤┬┴┼▲▼●○×≤≥∞□≈⋮⌂üäößéèàçñ♪↻★☆"; // EXTRA in tools/build.py
const SWAP = { "[": "(", "]": ")", "*": "·", "`": "'", "\u2212": "–", "\u2032": "'", "\u2033": '"', "ß": "ss", "æ": "ae", "Æ": "AE",
  "ø": "o", "Ø": "O", "ł": "l", "Ł": "L", "đ": "d", "µ": "u", "μ": "u", "π": "pi", "°": " deg", "⟨": "<", "⟩": ">", "′": "'" };
const SKIP = "style, script, table:not(.wikitable), figure, .thumb, .gallery, .noprint, .navbox, .metadata, .mw-editsection, " +
  ".reference, .reflist, .references, .refbegin, .toc, .shortdescription, .hatnote, .infobox, .sidebar, .mw-empty-elt, .mw-ext-cite-error, audio, video";

function plain(text) { // only what the kernel's font has, and nothing that is markup there
  let out = "";
  for (const c of text.replace(/\s+/g, " ")) {
    if (SWAP[c] !== undefined) out += SWAP[c];
    else if ((c >= " " && c <= "~") || GLYPHS.includes(c)) out += c;
    else {
      const base = c.normalize("NFKD").replace(/[^ -~]/g, "");
      out += base || (/[\p{M}\p{Cf}]/u.test(c) ? "" : "?");
    }
  }
  return out.replace(/\?{2,}/g, "?");
}
function inline(node, base) {
  if (node.nodeType === 3) return plain(node.data);
  if (node.nodeType !== 1) return "";
  const tag = node.tagName, inner = () => [...node.childNodes].map(n => inline(n, base)).join("");
  if (tag === "BR") return " ";
  if (tag === "IMG") return node.classList.contains("mwe-math-fallback-image-inline") ? plain(node.alt) : "";
  if (tag === "MATH") return "";
  if (tag === "SUP") return "^" + inner();
  if (tag === "A") {
    const label = plain(node.textContent).trim(), href = node.getAttribute("href") || "";
    if (!label || !href || href[0] === "#" || node.querySelector("img")) return label;
    let url;
    try { url = new URL(href, base).href.replace(/^http:/, "https:").replace(/\(/g, "%28").replace(/\)/g, "%29"); } catch { return label; }
    return url.startsWith("https:") && url.length < 250 ? `[${label}](${url})` : label;
  }
  const mark = tag === "B" || tag === "STRONG" ? "**" : tag === "I" || tag === "EM" ? "*" : "";
  if (!mark || node.querySelector("a, b, i, strong, em")) return inner(); // the kernel's styles do not nest
  const text = inner().trim();
  return text && mark + text + mark;
}
// Text that would start with a directive or a bullet gets a space in front.
const line = text => (text = text.replace(/ +/g, " ").trim()) && text.replace(/^(?=[#!@`-])/, " ");
function blocks(root, base) {
  let out = "", run = "";
  const flush = () => { const text = line(run); if (text) out += text + "\n\n"; run = ""; };
  for (const node of root.childNodes) {
    const tag = node.nodeType === 1 ? node.tagName : "";
    if (/^H[1-6]$/.test(tag)) { flush(); out += (tag < "H3" ? "\n## " : "\n### ") + plain(node.textContent).trim() + "\n"; }
    else if (/^(UL|OL|DL)$/.test(tag)) {
      flush();
      for (const item of node.children) {
        const nested = [...item.querySelectorAll(":scope > ul, :scope > ol, :scope > dl")];
        nested.forEach(n => n.remove());
        const text = line(inline(item, base));
        if (text) out += "- " + text.trim() + "\n";
        nested.forEach(n => { out += blocks({ childNodes: [n] }, base).replace(/\n+$/, "\n"); });
      }
      out += "\n";
    } else if (tag === "PRE") { flush(); out += "```\n" + node.textContent.split("\n").map(plainCode).join("\n").trimEnd() + "\n```\n"; }
    else if (tag === "TABLE") {
      flush();
      for (const row of node.rows) {
        const cells = [...row.cells].map(c => plain(c.textContent).trim()).filter(Boolean);
        if (cells.length) out += "- " + cells.join(" · ") + "\n";
      }
      out += "\n";
    } else if (/^(P|DIV|SECTION|BLOCKQUOTE|CENTER)$/.test(tag)) { flush(); out += blocks(node, base); }
    else run += inline(node, base);
  }
  flush();
  return out;
}
const plainCode = text => text.replace(/\t/g, "    ").replace(/[^ -~]/g, c => GLYPHS.includes(c) ? c : "?").replace(/^```/, " ```");

export function toDocument(html, base) {
  const body = new DOMParser().parseFromString(html, "text/html").body; // inert: runs and loads nothing
  body.querySelectorAll(SKIP).forEach(n => n.remove());
  return blocks(body, base).replace(/\n{3,}/g, "\n\n");
}

async function wikipedia(url) {
  const api = async params => {
    const query = new URLSearchParams({ format: "json", formatversion: 2, origin: "*", ...params });
    const r = await fetch(`https://${url.hostname.replace(".m.", ".")}/w/api.php?${query}`, { signal: AbortSignal.timeout(15000) });
    if (!r.ok) throw new Error("Wikipedia answered " + r.status);
    const data = await r.json();
    if (data.error) throw new Error(data.error.info);
    return data;
  };
  const search = url.searchParams.get("search");
  if (search !== null) {
    const found = (await api({ action: "query", list: "search", srsearch: search, srlimit: url.searchParams.get("limit") ?? 20 })).query.search;
    const items = found.map(({ title, snippet }) => {
      const page = new URL("/wiki/" + encodeURIComponent(title.replace(/ /g, "_")), url);
      const text = new DOMParser().parseFromString(snippet, "text/html").body.textContent;
      return `[${plain(title)}](${page.href.replace(/\(/g, "%28").replace(/\)/g, "%29")})\n${line(plain(text))}…\n`;
    });
    return `# ${plain(search)}\n*Wikipedia search*\n\n${items.join("\n") || "Nothing found.\n"}`;
  }
  const title = url.pathname.startsWith("/wiki/") ? decodeURIComponent(url.pathname.slice(6)) : "Main_Page";
  const { parse } = await api({ action: "parse", page: title, prop: "text", redirects: 1, disableeditsection: 1 });
  return `# ${plain(parse.title)}\n*From Wikipedia, CC BY-SA 4.0*\n\n${toDocument(parse.text, url)}\n!url ${url.href}|Open on Wikipedia\n`;
}

const linkTo = url => new URL(url).href.replace(/^http:/, "https:").replace(/\(/g, "%28").replace(/\)/g, "%29");
// Mwmbl is a non-profit, open-source engine that answers any site. Wikipedia
// joins in, and stands in when Mwmbl is out of reach.
async function search(words) {
  const [web, wiki] = await Promise.allSettled([
    fetch("https://mwmbl.org/api/v1/search/?s=" + encodeURIComponent(words), { signal: AbortSignal.timeout(9000) }).then(r => {
      if (!r.ok) throw new Error("Mwmbl answered " + r.status);
      return r.json();
    }),
    wikipedia(new URL("https://en.wikipedia.org/w/index.php?limit=3&search=" + encodeURIComponent(words))),
  ]);
  const join = parts => plain((parts ?? []).map(p => p.value).join("")).trim();
  const results = (web.value ?? []).filter(r => /^https?:/.test(r.url) && URL.canParse(r.url) && r.url.length < 240).slice(0, 25).map(r =>
    `[${join(r.title) || plain(r.url)}](${linkTo(r.url)})\n*${plain(new URL(r.url).hostname.replace(/^www\./, ""))}*\n${line(join(r.extract))}\n`);
  let out = `# ${plain(words)}\n\n`;
  if (results.length) out += results.join("\n") + "\n";
  else out += web.reason ? "The search engine did not answer. Here is what Wikipedia has.\n\n" : "Nothing found on the web.\n\n";
  if (wiki.value) out += "## On Wikipedia\n" + wiki.value.split("\n").slice(3).join("\n");
  return out;
}

// A live site sits in an <object> inside a frame of ours. An <object> says when
// a site refuses to be shown, which an <iframe> does not, and the sandbox of the
// frame around it holds for what is inside.
const SHELL = "<!doctype html><meta name=referrer content=no-referrer><style>*{margin:0}html{overflow:hidden;background:#fff}" +
  "object{display:block;width:100vw;height:100vh}</style><body>";

// This site can be visited inside itself. Browsers do not load a page within a
// page of the same address, so each level has its own. Each is a whole PC, too,
// so there is an end to it.
export const level = Number(new URLSearchParams(location.search).get("inside")) || 0;
const HOME = "sub1inear.github.io", DEEPEST = 3;

// emulator: the running V86. command: runs a shell command in the kernel.
// Every load has a number, which the kernel sends and gets back.
export function browser(emulator, command) {
  const sites = new Map(); // number -> { address, loads }
  return {
    async open(arg) {
      const [, number, at, room, text] = arg.match(/^(\d+) (\d+) (\d+) (.*)$/);
      let doc;
      try {
        const url = new URL(text);
        if (url.protocol === "os:" && url.pathname === "search") doc = await search(url.searchParams.get("q"));
        else if (url.protocol !== "https:") throw new Error("Only https addresses work here.");
        else if (url.hostname.endsWith(".wikipedia.org")) doc = await wikipedia(url);
        else {
          let address = url.href;
          if (url.hostname === HOME && /^\/(index\.html)?$/.test(url.pathname)) {
            if (level >= DEEPEST) throw new Error(`This is a computer in a computer in a computer in a computer. That is deep enough.`);
            address = new URL(`?inside=${level + 1}${url.hash}`, location.origin + location.pathname).href;
          }
          sites.set(number, { address, loads: 0 });
          command("browse --frame " + number);
          return;
        }
      } catch (error) {
        doc = `# Could not open this page\n${plain(error.message)}\n`;
      }
      let bytes = new TextEncoder().encode(doc);
      if (bytes.length >= room) bytes = bytes.slice(0, bytes.lastIndexOf(10, room - 2) + 1);
      emulator.write_memory(bytes, +at);
      command(`browse --doc ${number} ${bytes.length}`);
    },
    frame(number) {
      const frame = document.createElement("iframe"), site = sites.get(number);
      frame.title = "Web page";
      frame.sandbox = "allow-scripts allow-same-origin allow-forms allow-popups allow-popups-to-escape-sandbox";
      frame.style.background = "#fff";
      frame.srcdoc = SHELL;
      frame.addEventListener("load", () => {
        const object = frame.contentDocument.createElement("object");
        object.type = "text/html";
        object.addEventListener("load", () => site.loads++);
        object.addEventListener("error", () => command(`browse --blocked ${number} ${site.loads}`));
        object.data = site.address;
        frame.contentDocument.body.append(object);
      }, { once: true });
      return frame;
    },
    back(number) { // first through links followed inside the live site
      const site = sites.get(number);
      if (site?.loads > 1) { site.loads -= 2; history.back(); }
      else command("browse --back " + number);
    },
    closed(number) { sites.delete(number); },
  };
}
