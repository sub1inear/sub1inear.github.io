// The network half of the OS's web browser. Wikipedia has an open API, so its
// articles are turned into the kernel's own document format and drawn there.
// Any other site is shown live in a frame, if that site allows it.
const GLYPHS = "²√→←↑↓✓✗•·–—‘’“”…█▌░▒▓─│┌┐└┘├┤┬┴┼▲▼●○×≤≥∞□≈"; // EXTRA in tools/build.py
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
    const found = (await api({ action: "query", list: "search", srsearch: search, srlimit: 20 })).query.search;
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

// emulator: the running V86. command: runs a shell command in the kernel.
export function browser(emulator, command) {
  let request = 0, address = "", loads = 0;
  return {
    async open(arg) {
      const [, at, room, text] = arg.match(/^(\d+) (\d+) (.*)$/), mine = ++request;
      let doc, url;
      try {
        url = new URL(text);
        if (url.protocol !== "https:") throw new Error("Only https addresses work here.");
        if (!url.hostname.endsWith(".wikipedia.org")) {
          address = url.href;
          loads = 0;
          command("browse --frame");
          return;
        }
        doc = await wikipedia(url);
      } catch (error) {
        doc = `# Could not open this page\n${plain(error.message)}\n`;
      }
      if (mine !== request) return; // something else was asked for meanwhile
      let bytes = new TextEncoder().encode(doc);
      if (bytes.length >= room) bytes = bytes.slice(0, bytes.lastIndexOf(10, room - 2) + 1);
      emulator.write_memory(bytes, +at);
      command("browse --doc " + bytes.length);
    },
    frame() {
      const frame = document.createElement("iframe");
      frame.title = "Web page";
      frame.referrerPolicy = "no-referrer";
      frame.sandbox = "allow-scripts allow-same-origin allow-forms allow-popups allow-popups-to-escape-sandbox";
      frame.style.background = "#fff";
      frame.addEventListener("load", () => loads++);
      frame.src = address;
      return frame;
    },
    back() { // first through links followed inside the live site
      if (loads > 1) { loads -= 2; history.back(); }
      else command("browse --back");
    },
  };
}
