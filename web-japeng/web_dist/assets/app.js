const workspace = document.getElementById("workspace");
const paneGuide = document.getElementById("pane-guide");
const paneEditor = document.getElementById("pane-editor");
const modeBtns = document.querySelectorAll(".mode-btn");

const collapseGuideBtn = document.getElementById("collapse-guide-btn");
const collapseEditorBtn = document.getElementById("collapse-editor-btn");
const expandGuideStrip = document.getElementById("expand-guide-strip");
const expandEditorStrip = document.getElementById("expand-editor-strip");

const tocSidebar = document.getElementById("toc-sidebar");
const toggleTocBtn = document.getElementById("toggle-toc-btn");
const tocExpandAllBtn = document.getElementById("toc-expand-all");
const tocCollapseAllBtn = document.getElementById("toc-collapse-all");
const tocNav = document.getElementById("toc-nav");
const guideScroll = document.getElementById("guide-scroll");
const guideContent = document.getElementById("guide-content");

const editor = document.getElementById("editor");
const lineNumbers = document.getElementById("line-numbers");
const output = document.getElementById("output");
const runBtn = document.getElementById("run-btn");
const clearBtn = document.getElementById("clear-btn");
const statusBadge = document.getElementById("status-badge");

let activeQuiz = null;    // 現在挑戦中の練習問題 { id, title, expect, cardEl }
let lastStdoutLines = []; // 直近の実行における標準出力

// =========================================
// 1. Markdown → HTML 自動変換エンジン（練習問題 quiz 対応）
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
    const rawLang = (parts[0] || "ja").toLowerCase();

    // 練習問題ブロック (```quiz タイトル)
    if (rawLang === "quiz") {
      const title = parts.slice(1).join(" ") || "練習問題";
      let qLang = "ja";
      let expect = "";
      let hint = "";
      const bodyLines = [];

      code.replace(/\n$/, "").split("\n").forEach((line) => {
        const trimmed = line.trim();
        if (trimmed.startsWith("// @lang:")) {
          qLang = trimmed.replace("// @lang:", "").trim();
        } else if (trimmed.startsWith("// @expect:")) {
          expect = trimmed.replace("// @expect:", "").trim();
        } else if (trimmed.startsWith("// @hint:")) {
          hint = trimmed.replace("// @hint:", "").trim();
        } else {
          bodyLines.push(line);
        }
      });

      const idx = codeBlocks.length;
      codeBlocks.push(
        `<div class="quiz-card" data-quiz-id="quiz-${idx}" data-lang="${escapeHtml(qLang)}" data-expect="${escapeHtml(expect)}" data-hint="${escapeHtml(hint)}" data-title="${escapeHtml(title)}">` +
        `<pre><code>${escapeHtml(bodyLines.join("\n"))}</code></pre>` +
        `</div>`
      );
      return `\n\x00CBLOCK${idx}\x00\n`;
    }

    // 通常のサンプルコードブロック
    const isRunnable = ["ja", "jje", "en", "je"].includes(rawLang);
    const lang = (rawLang === "en" || rawLang === "je") ? "en" : "ja";
    const title = parts.slice(1).join(" ") || (isRunnable ? (lang === "en" ? "サンプル (English)" : "サンプル (日本語)") : "コード例");

    const idx = codeBlocks.length;
    codeBlocks.push(
      `<div class="code-sample" data-lang="${lang}" data-runnable="${isRunnable}" data-title="${escapeHtml(title)}">` +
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
      flushPara(); flushUl(); flushOl(); flushTable();
      quoteBuf.push(line.slice(2).trim());
      continue;
    } else if (quoteBuf.length > 0) {
      flushQuote();
    }

    if (line.startsWith("|") && line.endsWith("|")) {
      flushPara(); flushUl(); flushOl(); flushQuote();
      tableBuf.push(line);
      continue;
    } else if (tableBuf.length > 0) {
      flushTable();
    }

    if (line.startsWith("- ") || line.startsWith("* ")) {
      flushPara(); flushOl(); flushQuote(); flushTable();
      ulBuf.push(line.slice(2).trim());
      continue;
    } else if (ulBuf.length > 0) {
      flushUl();
    }

    const olMatch = line.match(/^\d+\.\s+(.*)$/);
    if (olMatch) {
      flushPara(); flushUl(); flushQuote(); flushTable();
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
// 2. 目次生成・サンプルボタン・練習問題カード構築
// =========================================
let tocLinks = [];
let headingElements = [];

function buildTableOfContents() {
  tocNav.innerHTML = "";
  tocLinks = [];
  headingElements = [];

  const chapters = guideContent.querySelectorAll(".chapter");
  let headingIndex = 0;

  chapters.forEach((chapterEl, chapIdx) => {
    const chapterTitle = chapterEl.dataset.chapter || `第${chapIdx + 1}章`;
    const headings = chapterEl.querySelectorAll("h2, h3");
    if (headings.length === 0) return;

    const groupDiv = document.createElement("div");
    groupDiv.className = "toc-chapter";

    const chapterBtn = document.createElement("button");
    chapterBtn.type = "button";
    chapterBtn.className = "toc-chapter-btn";
    chapterBtn.innerHTML = `<span class="toc-arrow">▼</span><span>${escapeHtml(chapterTitle)}</span>`;
    chapterBtn.addEventListener("click", () => {
      groupDiv.classList.toggle("is-closed");
    });

    const ul = document.createElement("ul");
    ul.className = "toc-items";

    headings.forEach((hEl) => {
      const id = `sec-${headingIndex++}`;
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
}

function attachSampleButtons() {
  guideContent.querySelectorAll(".code-sample").forEach((box) => {
    const codeEl = box.querySelector("code");
    if (!codeEl) return;

    const title = box.dataset.title || "サンプルコード";
    const lang = box.dataset.lang || "ja";
    const isRunnable = box.dataset.runnable === "true";

    const bar = document.createElement("div");
    bar.className = "code-sample-bar";

    const titleSpan = document.createElement("span");
    titleSpan.textContent = title;

    const actionBtn = document.createElement("button");
    actionBtn.type = "button";
    actionBtn.className = "try-sample-btn";

    if (isRunnable) {
      actionBtn.textContent = "エディタに送る ▶";
      actionBtn.addEventListener("click", () => {
        activeQuiz = null; // サンプル送信時は練習問題モードを解除
        editor.value = codeEl.textContent.trim();
        updateLineNumbers();

        const radioVal = lang === "en" ? "0" : "1";
        const radio = document.querySelector(`input[name="lang"][value="${radioVal}"]`);
        if (radio) radio.checked = true;

        if (workspace.dataset.mode === "guide") {
          setViewMode("split");
        }
        paneEditor.classList.remove("is-collapsed");
        setStatus("待機中");
        editor.focus();
      });
    } else {
      actionBtn.textContent = "コピー";
      actionBtn.addEventListener("click", () => {
        navigator.clipboard.writeText(codeEl.textContent.trim());
        actionBtn.textContent = "コピー完了 ✓";
        setTimeout(() => (actionBtn.textContent = "コピー"), 1500);
      });
    }

    bar.appendChild(titleSpan);
    bar.appendChild(actionBtn);
    box.insertBefore(bar, box.firstChild);
  });
}

function attachQuizCards() {
  guideContent.querySelectorAll(".quiz-card").forEach((card) => {
    const codeEl = card.querySelector("code");
    if (!codeEl) return;

    const id = card.dataset.quizId;
    const title = card.dataset.title;
    const lang = card.dataset.lang || "ja";
    const expect = card.dataset.expect || "";
    const hint = card.dataset.hint || "";

    const header = document.createElement("div");
    header.className = "quiz-header";

    const titleSpan = document.createElement("span");
    titleSpan.className = "quiz-title";
    titleSpan.textContent = `📝 ${title}`;

    // ★ クリックで「クリア済み ⇔ 未クリア」を切り替えられるバッジ
    const badge = document.createElement("button");
    badge.type = "button";
    badge.className = "quiz-badge";
    badge.textContent = "未クリア";
    badge.title = "クリア済みのときクリックすると解除できます";
    badge.addEventListener("click", () => {
      if (card.classList.contains("is-solved")) {
        card.classList.remove("is-solved");
        badge.textContent = "未クリア";
        if (activeQuiz && activeQuiz.id === id) {
          setStatus(`挑戦中: ${title}`);
        }
      }
    });

    const leftGroup = document.createElement("div");
    leftGroup.style.display = "flex";
    leftGroup.style.alignItems = "center";
    leftGroup.style.gap = "8px";
    leftGroup.appendChild(titleSpan);
    leftGroup.appendChild(badge);
    header.appendChild(leftGroup);

    const actions = document.createElement("div");
    actions.className = "quiz-actions";

    const tryBtn = document.createElement("button");
    tryBtn.type = "button";
    tryBtn.className = "try-sample-btn";
    tryBtn.textContent = "挑戦する ▶";
    tryBtn.addEventListener("click", () => {
      activeQuiz = { id, title, expect, cardEl: card };
      editor.value = codeEl.textContent.trim();
      updateLineNumbers();

      const radioVal = lang === "en" ? "0" : "1";
      const radio = document.querySelector(`input[name="lang"][value="${radioVal}"]`);
      if (radio) radio.checked = true;

      if (workspace.dataset.mode === "guide") setViewMode("split");
      paneEditor.classList.remove("is-collapsed");
      output.innerHTML = "";
      setStatus(`挑戦中: ${title}`);
      editor.focus();
    });
    actions.appendChild(tryBtn);

    let hintBox = null;
    if (hint) {
      const hintBtn = document.createElement("button");
      hintBtn.type = "button";
      hintBtn.className = "secondary-btn";
      hintBtn.style.fontSize = "12px";
      hintBtn.style.padding = "3px 8px";
      hintBtn.textContent = "💡 ヒント";
      hintBtn.addEventListener("click", () => {
        hintBox.style.display = hintBox.style.display === "none" ? "block" : "none";
      });
      actions.appendChild(hintBtn);
    }

    header.appendChild(actions);
    card.insertBefore(header, card.firstChild);

    if (hint) {
      hintBox = document.createElement("div");
      hintBox.className = "quiz-hint";
      hintBox.style.display = "none";
      hintBox.textContent = "💡 ヒント: " + hint;
      card.appendChild(hintBox);
    }
  });
}

function evaluateQuizIfActive(exitCode) {
  if (!activeQuiz || !activeQuiz.expect) return;

  const judgeDiv = document.createElement("div");
  judgeDiv.className = "quiz-judge";

  if (exitCode !== 0) {
    judgeDiv.classList.add("is-fail");
    judgeDiv.textContent = "❌ エラーが発生しています。エラーメッセージを確認して修正してみましょう。";
    output.appendChild(judgeDiv);
    return;
  }

  const actualOut = lastStdoutLines.join("\n").trim();
  const expectedOut = activeQuiz.expect.replace(/\\n/g, "\n").trim();

  if (actualOut === expectedOut) {
    judgeDiv.classList.add("is-pass");
    judgeDiv.textContent = `🎉 正解です！（「${activeQuiz.title}」をクリアしました！）`;
    setStatus("🎉 正解！", "is-ok");

    activeQuiz.cardEl.classList.add("is-solved");
    const badge = activeQuiz.cardEl.querySelector(".quiz-badge");
    if (badge) badge.textContent = "✅ クリア済み";
  } else {
    judgeDiv.classList.add("is-fail");
    judgeDiv.textContent = `🤔 惜しい！出力が一致しません。\n期待される出力: ${expectedOut}\n実際の出力  : ${actualOut || "(出力なし)"}`;
  }

  output.appendChild(judgeDiv);
}

function updateActiveTocOnScroll() {
  if (headingElements.length === 0) return;
  const scrollTop = guideScroll.scrollTop;
  let currentId = headingElements[0].id;

  for (const hEl of headingElements) {
    if (hEl.offsetTop - 80 <= scrollTop) {
      currentId = hEl.id;
    } else {
      break;
    }
  }

  tocLinks.forEach(({ id, linkEl, chapterGroup }) => {
    const active = id === currentId;
    linkEl.classList.toggle("is-active", active);
    if (active) {
      chapterGroup.classList.remove("is-closed");
    }
  });
}

// =========================================
// 3. 4コース定義と切り替え制御
// =========================================
const COURSES = {
  "beginner": {
    md: "./docs/guides/beginner.md",
    title: "🌱 プログラミング入門（日本語構文）",
    lang: "1",
    sample: `「こんにちは、JapEng！」・println。`
  },
  "exp-ja": {
    md: "./docs/guides/exp_ja.md",
    title: "🇯🇵 日本語構文リファレンス（経験者向け）",
    lang: "1",
    sample: `数列: リスト型<整数型>。\n数列・追加(10)。\n数列・追加(20)。\n「要素数: {数列・長さ}」・println。`
  },
  "exp-en": {
    md: "./docs/guides/exp_en.md",
    title: "🇺🇸 English Syntax Reference (経験者向け)",
    lang: "0",
    sample: `nums: List<Integer>;\nnums.push(10);\nnums.push(20);\n"Count: {nums.length}".println;`
  },
  "exp-dual": {
    md: "./docs/guides/exp_dual.md",
    title: "🔄 日英バイリンガル比較ガイド",
    lang: "1",
    sample: `// 日本語 (.jje) と英語 (.je) を切り替えて試せます\n合計: 整数型 = 10 + 20。\n「計算結果: {合計}」・println。`
  }
};

const courseTabs = document.querySelectorAll(".course-tab");
const guidePaneTitle = document.querySelector("#pane-guide .pane-title");

async function selectCourse(courseId, updateUrl = true) {
  const course = COURSES[courseId] ? courseId : "beginner";
  const config = COURSES[course];

  activeQuiz = null;
  courseTabs.forEach((tab) => {
    tab.classList.toggle("is-active", tab.dataset.course === course);
  });

  if (guidePaneTitle) {
    guidePaneTitle.textContent = config.title;
  }

  const radio = document.querySelector(`input[name="lang"][value="${config.lang}"]`);
  if (radio) radio.checked = true;
  editor.value = config.sample;
  updateLineNumbers();
  output.innerHTML = "";
  setStatus("待機中");

  if (updateUrl) {
    const url = new URL(window.location);
    url.searchParams.set("course", course);
    window.history.replaceState({}, "", url);
  }

  guideScroll.scrollTop = 0;
  try {
    const res = await fetch(config.md, { cache: "no-store" });
    if (!res.ok) throw new Error("HTTP " + res.status);
    const mdText = await res.text();
    guideContent.innerHTML = renderMarkdownToHtml(mdText);
    buildTableOfContents();
    attachSampleButtons();
    attachQuizCards();
    updateActiveTocOnScroll();
  } catch (err) {
    guideContent.innerHTML = `<div class="callout callout-warn"><strong>読み込みエラー：</strong> <code>${escapeHtml(config.md)}</code> が見つかりません。</div>`;
  }
}

courseTabs.forEach((tab) => {
  tab.addEventListener("click", () => selectCourse(tab.dataset.course, true));
});

document.getElementById("reset-all-quizzes-btn")?.addEventListener("click", () => {
  guideContent.querySelectorAll(".quiz-card.is-solved").forEach((card) => {
    card.classList.remove("is-solved");
    const badge = card.querySelector(".quiz-badge");
    if (badge) badge.textContent = "未クリア";
  });
  activeQuiz = null;
  setStatus("待機中");
});

const initialCourse = new URLSearchParams(window.location.search).get("course") || "beginner";
selectCourse(initialCourse, false);
guideScroll.addEventListener("scroll", updateActiveTocOnScroll);

// =========================================
// 4. 目次開閉 & 3モード切替 & 片側縮小化
// =========================================
toggleTocBtn.addEventListener("click", () => {
  tocSidebar.classList.toggle("is-hidden");
});

tocExpandAllBtn.addEventListener("click", () => {
  document.querySelectorAll(".toc-chapter").forEach((el) => el.classList.remove("is-closed"));
});

tocCollapseAllBtn.addEventListener("click", () => {
  document.querySelectorAll(".toc-chapter").forEach((el) => el.classList.add("is-closed"));
});

function setViewMode(mode) {
  workspace.dataset.mode = mode;
  paneGuide.classList.remove("is-collapsed");
  paneEditor.classList.remove("is-collapsed");

  if (mode === "guide") {
    tocSidebar.classList.remove("is-hidden");
  }

  modeBtns.forEach((btn) => {
    btn.classList.toggle("is-active", btn.dataset.mode === mode);
  });
}

modeBtns.forEach((btn) => {
  btn.addEventListener("click", () => setViewMode(btn.dataset.mode));
});

collapseGuideBtn.addEventListener("click", () => {
  paneEditor.classList.remove("is-collapsed");
  paneGuide.classList.add("is-collapsed");
});

expandGuideStrip.addEventListener("click", () => {
  paneGuide.classList.remove("is-collapsed");
});

collapseEditorBtn.addEventListener("click", () => {
  paneGuide.classList.remove("is-collapsed");
  paneEditor.classList.add("is-collapsed");
});

expandEditorStrip.addEventListener("click", () => {
  paneEditor.classList.remove("is-collapsed");
});

// =========================================
// 5. エディタ行番号・ショートカット・Wasm実行
// =========================================
function updateLineNumbers() {
  const lines = editor.value.split("\n").length;
  let nums = "";
  for (let i = 1; i <= lines; i++) {
    nums += i + "\n";
  }
  lineNumbers.textContent = nums;
}

editor.addEventListener("input", updateLineNumbers);
editor.addEventListener("scroll", () => {
  lineNumbers.scrollTop = editor.scrollTop;
});

editor.addEventListener("keydown", (e) => {
  if (e.key === "Tab") {
    e.preventDefault();
    const start = editor.selectionStart;
    const end = editor.selectionEnd;
    editor.value = editor.value.substring(0, start) + "    " + editor.value.substring(end);
    editor.selectionStart = editor.selectionEnd = start + 4;
    updateLineNumbers();
  }
  if ((e.ctrlKey || e.metaKey) && e.key === "Enter") {
    e.preventDefault();
    if (!runBtn.disabled) executeCode();
  }
});

function stripAnsi(str) {
  return str.replace(/\x1b\[[0-9;]*m/g, "");
}

function appendOutput(text, isError = false) {
  const clean = stripAnsi(text);
  if (!isError) {
    lastStdoutLines.push(clean);
  }
  const span = document.createElement("span");
  if (isError) span.className = "err";
  span.textContent = clean + "\n";
  output.appendChild(span);
}

function setStatus(text, type = "") {
  statusBadge.textContent = text;
  statusBadge.className = "status-badge" + (type ? ` ${type}` : "");
}

function executeCode() {
  output.innerHTML = "";
  lastStdoutLines = [];
  const code = editor.value;
  const isJa = document.querySelector('input[name="lang"]:checked').value === "1" ? 1 : 0;

  const exitCode = Module.ccall("run_code", "number", ["string", "number"], [code, isJa]);
  if (exitCode === 0) {
    setStatus("実行完了", "is-ok");
  } else {
    setStatus("エラーあり", "is-err");
  }
  evaluateQuizIfActive(exitCode);
}

runBtn.addEventListener("click", executeCode);

clearBtn.addEventListener("click", () => {
  activeQuiz = null;
  editor.value = "";
  output.innerHTML = "";
  updateLineNumbers();
  setStatus("待機中");
});

window.Module = {
  locateFile: function (path) {
    return "./wasm/" + path;
  },
  print: function (text) {
    appendOutput(text, false);
  },
  printErr: function (text) {
    appendOutput(text, true);
  },
  onRuntimeInitialized: function () {
    Module.ccall("init_runtime", null, [], []);
    runBtn.disabled = false;
    runBtn.textContent = "▶ 実行する";
    setStatus("待機中");
  }
};
