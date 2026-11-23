// =========================================
// 1. Markdown → HTML 自動変換エンジン
// =========================================
function escapeHtml(str) {
  return str
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;");
}

function formatInline(text) {
  const inlineCodes = [];
  let escaped = text.replace(/\x60([^\x60]+)\x60/g, (_, code) => {
    const idx = inlineCodes.length;
    inlineCodes.push(`<code>${escapeHtml(code)}</code>`);
    return `\x00ICODE${idx}\x00`;
  });

  escaped = escapeHtml(escaped);
  escaped = escaped.replace(/\*\*([^*]+)\*\*/g, "<strong>$1</strong>");
  escaped = escaped.replace(/\[([^\]]+)\]\(([^)\s]+)\)/g, '<a href="$2" target="_blank" rel="noopener">$1</a>');
  escaped = escaped.replace(/\x00ICODE(\d+)\x00/g, (_, idx) => inlineCodes[idx]);
  return escaped;
}

function renderMarkdownToHtml(md) {
  const normalizedMd = md.replace(/\r\n/g, "\n");
  const codeBlocks = [];

  const preprocessed = normalizedMd.replace(/\x60{3}([^\n]*)\n([\s\S]*?)\x60{3}/g, (_, header, code) => {
    const parts = header.trim().split(/\s+/);
    const rawLang = (parts[0] || "text").toLowerCase();
    const title = parts.slice(1).join(" ") || "コード例";

    const idx = codeBlocks.length;
    codeBlocks.push(
      `<div class="code-sample" data-lang="${escapeHtml(rawLang)}" data-runnable="false" data-title="${escapeHtml(title)}">` +
      `<pre><code>${escapeHtml(code.replace(/\n$/, ""))}</code></pre>` +
      `</div>`
    );
    return `\n\x00CBLOCK${idx}\x00\n`;
  });

  const lines = preprocessed.split("\n");
  let html = "";
  let inChapter = false;
  let paraBuf = [];
  let ulBuf = [];
  let olBuf = [];
  let quoteBuf = [];
  let tableBuf = [];

  function flushPara() {
    if (paraBuf.length > 0) {
      html += `<p>${paraBuf.map(formatInline).join("<br>")}</p>\n`;
      paraBuf = [];
    }
  }
  function flushUl() {
    if (ulBuf.length > 0) {
      html += "<ul>\n" + ulBuf.map((item) => `  <li>${formatInline(item)}</li>`).join("\n") + "\n</ul>\n";
      ulBuf = [];
    }
  }
  function flushOl() {
    if (olBuf.length > 0) {
      html += "<ol>\n" + olBuf.map((item) => `  <li>${formatInline(item)}</li>`).join("\n") + "\n</ol>\n";
      olBuf = [];
    }
  }
  function flushQuote() {
    if (quoteBuf.length > 0) {
      const joined = quoteBuf.join(" ");
      const isWarn = joined.startsWith("**注意") || joined.startsWith("**警告");
      html += `<div class="callout ${isWarn ? "callout-warn" : "callout-tip"}">${quoteBuf.map(formatInline).join("<br>")}</div>\n`;
      quoteBuf = [];
    }
  }
  function flushTable() {
    if (tableBuf.length >= 2) {
      const parseRow = (row) => row.replace(/^\||\|$/g, "").split("|").map((cell) => cell.trim());
      const headers = parseRow(tableBuf[0]);
      const bodyStart = /^[\s|:-]+$/.test(tableBuf[1]) ? 2 : 1;
      html += `<table class="syntax-table"><thead><tr>`;
      headers.forEach((h) => (html += `<th>${formatInline(h)}</th>`));
      html += `</tr></thead><tbody>`;
      for (let r = bodyStart; r < tableBuf.length; r++) {
        const cells = parseRow(tableBuf[r]);
        html += `<tr>`;
        cells.forEach((c) => (html += `<td>${formatInline(c)}</td>`));
        html += `</tr>`;
      }
      html += `</tbody></table>\n`;
    }
    tableBuf = [];
  }
  function flushAll() {
    flushPara();
    flushUl();
    flushOl();
    flushQuote();
    flushTable();
  }

  for (const rawLine of lines) {
    const line = rawLine.trim();
    if (line === "") {
      flushAll();
      continue;
    }

    const cbMatch = line.match(/^\x00CBLOCK(\d+)\x00$/);
    if (cbMatch) {
      flushAll();
      html += codeBlocks[cbMatch[1]] + "\n";
      continue;
    }

    if (line.startsWith("# ")) {
      flushAll();
      if (inChapter) html += `</section>\n`;
      const chapTitle = line.slice(2).trim();
      html += `<section class="chapter" data-chapter="${escapeHtml(chapTitle)}">\n<h1>${formatInline(chapTitle)}</h1>\n`;
      inChapter = true;
      continue;
    }
    if (line.startsWith("## ")) {
      flushAll();
      html += `<h2>${formatInline(line.slice(3).trim())}</h2>\n`;
      continue;
    }
    if (line.startsWith("### ")) {
      flushAll();
      html += `<h3>${formatInline(line.slice(4).trim())}</h3>\n`;
      continue;
    }
    if (line.startsWith("#### ")) {
      flushAll();
      html += `<h4>${formatInline(line.slice(5).trim())}</h4>\n`;
      continue;
    }

    if (line.startsWith("> ")) {
      flushPara();
      flushUl();
      flushOl();
      flushTable();
      quoteBuf.push(line.slice(2).trim());
      continue;
    } else if (quoteBuf.length > 0) {
      flushQuote();
    }

    if (line.startsWith("|") && line.endsWith("|")) {
      flushPara();
      flushUl();
      flushOl();
      flushQuote();
      tableBuf.push(line);
      continue;
    } else if (tableBuf.length > 0) {
      flushTable();
    }

    if (line.startsWith("- ") || line.startsWith("* ")) {
      flushPara();
      flushOl();
      flushQuote();
      flushTable();
      ulBuf.push(line.slice(2).trim());
      continue;
    } else if (ulBuf.length > 0) {
      flushUl();
    }

    const olMatch = line.match(/^\d+\.\s+(.*)$/);
    if (olMatch) {
      flushPara();
      flushUl();
      flushQuote();
      flushTable();
      olBuf.push(olMatch[1].trim());
      continue;
    } else if (olBuf.length > 0) {
      flushOl();
    }

    paraBuf.push(line);
  }

  flushAll();
  if (inChapter) html += `</section>\n`;
  return html;
}

// =========================================
// 2. ドキュメントページ初期化
// =========================================
async function initDocPage(mdPath, nextHtml = "") {
  const contentEl = document.getElementById("guide-content");
  const tocNav = document.getElementById("toc-nav");
  const scrollEl = document.getElementById("guide-scroll");
  const tocSidebar = document.getElementById("toc-sidebar");

  try {
    const res = await fetch(mdPath, { cache: "no-store" });
    if (!res.ok) throw new Error("HTTP " + res.status);
    const mdText = await res.text();
    contentEl.innerHTML = renderMarkdownToHtml(mdText) + nextHtml;
  } catch (e) {
    contentEl.innerHTML = `<div class="callout callout-warn"><strong>読み込みエラー：</strong> <code>${escapeHtml(mdPath)}</code> を読み込めませんでした。</div>`;
    return;
  }

  // コピーボタン付与
  contentEl.querySelectorAll(".code-sample").forEach((box) => {
    const codeEl = box.querySelector("code");
    if (!codeEl) return;
    const bar = document.createElement("div");
    bar.className = "code-sample-bar";
    bar.innerHTML = `<span>${escapeHtml(box.dataset.title || "コード例")}</span>`;

    const copyBtn = document.createElement("button");
    copyBtn.type = "button";
    copyBtn.className = "try-sample-btn";
    copyBtn.textContent = "コピー";
    copyBtn.addEventListener("click", () => {
      navigator.clipboard.writeText(codeEl.textContent.trim());
      copyBtn.textContent = "コピー完了 ✓";
      setTimeout(() => (copyBtn.textContent = "コピー"), 1500);
    });
    bar.appendChild(copyBtn);
    box.insertBefore(bar, box.firstChild);
  });

  // 折りたたみ目次生成
  const tocLinks = [];
  const headingElements = [];
  let idx = 0;

  contentEl.querySelectorAll(".chapter").forEach((chapterEl, chapIdx) => {
    const chapterTitle = chapterEl.dataset.chapter || `第${chapIdx + 1}章`;
    const headings = chapterEl.querySelectorAll("h2, h3");
    if (headings.length === 0) return;

    const groupDiv = document.createElement("div");
    groupDiv.className = "toc-chapter";

    const chapterBtn = document.createElement("button");
    chapterBtn.type = "button";
    chapterBtn.className = "toc-chapter-btn";
    chapterBtn.innerHTML = `<span class="toc-arrow">▼</span><span>${escapeHtml(chapterTitle)}</span>`;
    chapterBtn.addEventListener("click", () => groupDiv.classList.toggle("is-closed"));

    const ul = document.createElement("ul");
    ul.className = "toc-items";

    headings.forEach((hEl) => {
      const id = `sec-${idx++}`;
      hEl.id = id;
      headingElements.push(hEl);

      const li = document.createElement("li");
      const a = document.createElement("a");
      a.href = `#${id}`;
      a.textContent = hEl.textContent;
      a.className = "toc-link" + (hEl.tagName === "H3" ? " is-h3" : "");
      a.addEventListener("click", (e) => {
        e.preventDefault();
        hEl.scrollIntoView({ behavior: "smooth", block: "start" });
      });

      li.appendChild(a);
      ul.appendChild(li);
      tocLinks.push({ id, linkEl: a, chapterGroup: groupDiv });
    });

    groupDiv.appendChild(chapterBtn);
    groupDiv.appendChild(ul);
    tocNav.appendChild(groupDiv);
  });

  function updateActiveToc() {
    if (headingElements.length === 0) return;
    let currentId = headingElements[0].id;
    for (const hEl of headingElements) {
      if (hEl.offsetTop - 80 <= scrollEl.scrollTop) currentId = hEl.id;
      else break;
    }
    tocLinks.forEach(({ id, linkEl, chapterGroup }) => {
      const active = id === currentId;
      linkEl.classList.toggle("is-active", active);
      if (active) chapterGroup.classList.remove("is-closed");
    });
  }

  scrollEl.addEventListener("scroll", updateActiveToc);
  updateActiveToc();

  document.getElementById("toggle-toc-btn")?.addEventListener("click", () => {
    tocSidebar?.classList.toggle("is-hidden");
  });
  document.getElementById("toc-expand-all")?.addEventListener("click", () => {
    document.querySelectorAll(".toc-chapter").forEach((el) => el.classList.remove("is-closed"));
  });
  document.getElementById("toc-collapse-all")?.addEventListener("click", () => {
    document.querySelectorAll(".toc-chapter").forEach((el) => el.classList.add("is-closed"));
  });
}
