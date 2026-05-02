const API = '';

// ── Helpers ───────────────────────────────────────────────────────────────────

function fmt(n) {
  return '$' + Number(n).toLocaleString('zh-TW', { minimumFractionDigits: 0 });
}
function today()        { return new Date().toISOString().slice(0, 10); }
function currentMonth() { return new Date().toISOString().slice(0, 7); }
function currentYear()  { return String(new Date().getFullYear()); }

function pad2(n) { return n < 10 ? '0' + n : '' + n; }
function fmtDate(d) {
  return d.getFullYear() + '-' + pad2(d.getMonth() + 1) + '-' + pad2(d.getDate());
}

// Monday as start of week.
function startOfWeek(date) {
  const d = new Date(date);
  const day = d.getDay();
  const diff = day === 0 ? -6 : 1 - day;
  d.setDate(d.getDate() + diff);
  return fmtDate(d);
}

function periodRange(period, anchor) {
  if (period === 'month') {
    const [y, m] = anchor.split('-').map(Number);
    const last = new Date(y, m, 0);
    return {
      from: anchor + '-01',
      to:   fmtDate(last),
      label: `${y} 年 ${m} 月`,
    };
  }
  if (period === 'year') {
    return { from: anchor + '-01-01', to: anchor + '-12-31', label: `${anchor} 年` };
  }
  // week
  const start = new Date(anchor);
  const end   = new Date(anchor);
  end.setDate(end.getDate() + 6);
  return { from: fmtDate(start), to: fmtDate(end), label: `${fmtDate(start)} 至 ${fmtDate(end)}` };
}

function shiftAnchor(period, anchor, delta) {
  if (period === 'month') {
    const d = new Date(anchor + '-01');
    d.setMonth(d.getMonth() + delta);
    return d.toISOString().slice(0, 7);
  }
  if (period === 'year') {
    return String(parseInt(anchor) + delta);
  }
  const d = new Date(anchor);
  d.setDate(d.getDate() + delta * 7);
  return fmtDate(d);
}

function defaultAnchor(period) {
  if (period === 'month') return currentMonth();
  if (period === 'year')  return currentYear();
  return startOfWeek(new Date());
}

async function apiFetch(path, options = {}) {
  const res  = await fetch(API + path, options);
  const data = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(data.error || `HTTP ${res.status}`);
  return data;
}

function showMsg(id, text, isError = false) {
  const el = document.getElementById(id);
  if (!el) return;
  el.textContent = text;
  el.className   = 'msg ' + (isError ? 'error' : 'success');
  setTimeout(() => { el.textContent = ''; el.className = 'msg'; }, 3000);
}

// ── State ─────────────────────────────────────────────────────────────────────

const state = {
  config: null,                       // { name, path, family_name, excel_path } | null
  dashboardPeriod: 'month',           // 'week' | 'month' | 'year'
  dashboardAnchor: currentMonth(),    // shape depends on period
  members: [],
  expenseCategories: [],
  incomeCategories: [],
  subcategories: [],                  // [{id, category_id, name}]
  selectedType: 'expense',
  currentView: 'dashboard',
  recurring: [],
};

// ── Navigation ────────────────────────────────────────────────────────────────

function navigate(view) {
  // Block navigation away from settings until config + excel_path are both set.
  const ready = state.config && state.config.excel_path;
  if (!ready && view !== 'settings') view = 'settings';

  state.currentView = view;
  document.querySelectorAll('.view').forEach(v => v.classList.remove('active'));
  document.querySelectorAll('.nav-btn').forEach(b => b.classList.remove('active'));
  document.getElementById('view-' + view).classList.add('active');
  document.querySelector(`[data-view="${view}"]`)?.classList.add('active');

  if (view === 'dashboard')    loadDashboard();
  if (view === 'transactions') loadTransactions();
  if (view === 'members')      renderMembers();
  if (view === 'categories')   renderCategories();
  if (view === 'add')          refreshAddForm();
  if (view === 'recurring')    loadRecurring();
  if (view === 'settings')     loadSettingsView();

  updateConfigUiState();
}

document.querySelectorAll('.nav-btn').forEach(btn => {
  btn.addEventListener('click', () => navigate(btn.dataset.view));
});
document.getElementById('goto-settings-btn').addEventListener('click', () => navigate('settings'));

// ── Config UI lock-state ──────────────────────────────────────────────────────

function updateConfigUiState() {
  const loaded   = state.config != null;
  const hasPath  = loaded && !!state.config.excel_path;
  const ready    = loaded && hasPath;

  // Sidebar nav: only Settings is clickable until a config + excel_path are set.
  document.querySelectorAll('.nav-btn').forEach(btn => {
    if (btn.dataset.view !== 'settings') btn.classList.toggle('disabled', !ready);
  });

  // Family name in logo (editable only when a config is loaded)
  const fnEl = document.getElementById('family-name');
  fnEl.textContent     = loaded ? state.config.family_name : '家庭記帳';
  fnEl.contentEditable = loaded ? 'true' : 'false';

  // Sidebar footer
  const footer = document.getElementById('config-footer');
  footer.textContent = loaded ? `設定檔：${state.config.name}` : '尚未載入設定檔';

  // Overlay
  const overlay = document.getElementById('no-config-overlay');
  const title   = document.getElementById('overlay-title');
  const desc    = document.getElementById('overlay-desc');
  if (!ready && state.currentView !== 'settings') {
    if (!loaded) {
      title.textContent = '尚未建立設定檔';
      desc.textContent  = '請先到「設定」頁面新增或開啟設定檔，才能開始記帳。';
    } else {
      title.textContent = '尚未設定 Excel 匯出路徑';
      desc.textContent  = '此家庭尚未設定 Excel 匯出路徑，請先到「設定」頁面填寫後才能使用其他功能。';
    }
    overlay.style.display = 'flex';
  } else {
    overlay.style.display = 'none';
  }
}

// ── Family-name inline editor ─────────────────────────────────────────────────

const familyNameEl = document.getElementById('family-name');

familyNameEl.addEventListener('keydown', e => {
  if (e.key === 'Enter')  { e.preventDefault(); familyNameEl.blur(); }
  if (e.key === 'Escape') { familyNameEl.textContent = state.config?.family_name || '家庭記帳'; familyNameEl.blur(); }
});
familyNameEl.addEventListener('blur', async () => {
  if (!state.config) return;
  const newName = familyNameEl.textContent.trim();
  if (!newName) { familyNameEl.textContent = state.config.family_name; return; }
  if (newName === state.config.family_name) return;
  try {
    await apiFetch('/api/config', {
      method: 'PATCH',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ family_name: newName }),
    });
    state.config.family_name = newName;
    // sync the settings page input if it's mounted
    const inp = document.getElementById('edit-family-name');
    if (inp) inp.value = newName;
  } catch (e) {
    familyNameEl.textContent = state.config.family_name;
    alert('儲存失敗：' + e.message);
  }
});

// ── Load full state from backend ──────────────────────────────────────────────

async function loadConfig() {
  const data = await apiFetch('/api/config');
  state.config = data.loaded ? {
    name:        data.name,
    path:        data.path,
    family_name: data.family_name,
    excel_path:  data.excel_path,
  } : null;
}

async function loadAll() {
  if (!state.config) {
    state.members = [];
    state.expenseCategories = [];
    state.incomeCategories  = [];
    state.subcategories     = [];
    return;
  }
  const [members, cats, subs] = await Promise.all([
    apiFetch('/api/members'),
    apiFetch('/api/categories'),
    apiFetch('/api/subcategories'),
  ]);
  state.members = members;
  state.expenseCategories = cats.filter(c => c.type === 'expense');
  state.incomeCategories  = cats.filter(c => c.type === 'income');
  state.subcategories     = subs;
}

// ── Dashboard ─────────────────────────────────────────────────────────────────

async function loadDashboard() {
  if (!state.config) return;
  const r = periodRange(state.dashboardPeriod, state.dashboardAnchor);
  const summary = await apiFetch(`/api/summary?from=${r.from}&to=${r.to}`);

  document.getElementById('current-month-label').textContent = r.label;
  document.getElementById('dashboard-title').textContent =
    state.dashboardPeriod === 'week'  ? '週總覽' :
    state.dashboardPeriod === 'year'  ? '年總覽' : '月份總覽';

  document.getElementById('total-income').textContent  = fmt(summary.total_income);
  document.getElementById('total-expense').textContent = fmt(summary.total_expense);
  const surplusEl = document.getElementById('total-surplus');
  surplusEl.textContent = fmt(summary.surplus);
  surplusEl.style.color = summary.surplus >= 0 ? 'var(--green)' : 'var(--red)';

  renderExpenseBreakdown(summary.by_category || []);
  renderMemberBreakdown(summary.by_member || []);
}

function renderExpenseBreakdown(items) {
  renderCategoryBreakdown(items, 'expense', 'expense-breakdown', '本月無支出記錄');
}

function renderCategoryBreakdown(items, type, elId, emptyMsg) {
  const filtered = items.filter(i => i.type === type);
  const total = filtered.reduce((s, i) => s + i.amount, 0);
  const max   = filtered.reduce((m, i) => Math.max(m, i.amount), 0) || 1;
  const el    = document.getElementById(elId);
  if (!el) return;
  if (filtered.length === 0 || total === 0) {
    el.innerHTML = `<p style="color:var(--muted);font-size:.9rem">${emptyMsg}</p>`;
    return;
  }
  const barClass = type === 'expense' ? 'bar-expense' : 'bar-income';

  el.innerHTML = filtered.map((item, idx) => {
    const pctOfTotal = total > 0 ? (item.amount / total * 100) : 0;
    const subs = (item.subcategories || [])
      .filter(s => s.amount > 0)
      .sort((a, b) => b.amount - a.amount);
    const hasSubs = subs.length > 0;
    const subHtml = subs.map(s => {
      const subPct = item.amount > 0 ? (s.amount / item.amount * 100) : 0;
      const label  = s.name || '（未指定子分類）';
      return `
        <div class="sub-breakdown-row">
          <span class="sub-name">${escapeHtml(label)}</span>
          <span class="sub-meta">${fmt(s.amount)} / ${subPct.toFixed(1)}%</span>
        </div>`;
    }).join('');

    const toggle = hasSubs
      ? `<button class="sub-toggle" data-target="${elId}-sub-${idx}" aria-expanded="false"
                  title="展開子分類">
           <span class="chevron">▸</span>
           <span class="sub-toggle-label">${subs.length} 個子分類</span>
         </button>`
      : '';

    return `
      <div class="breakdown-row">
        <div class="breakdown-label">
          <span>${escapeHtml(item.category)}</span>
          <span>${fmt(item.amount)} / ${pctOfTotal.toFixed(1)}%</span>
        </div>
        <div class="bar-track">
          <div class="bar-fill ${barClass}" style="width:${(item.amount / max * 100).toFixed(1)}%"></div>
        </div>
        ${toggle}
        ${hasSubs ? `<div class="sub-breakdown" id="${elId}-sub-${idx}" hidden>${subHtml}</div>` : ''}
      </div>`;
  }).join('');

  // Wire up collapse toggles.
  el.querySelectorAll('.sub-toggle').forEach(btn => {
    btn.addEventListener('click', () => {
      const target = document.getElementById(btn.dataset.target);
      if (!target) return;
      const open = target.hidden;          // currently hidden → about to open
      target.hidden = !open;
      btn.setAttribute('aria-expanded', String(open));
      btn.classList.toggle('open', open);
    });
  });
}

function renderMemberBreakdown(items) {
  const el = document.getElementById('member-breakdown');
  if (items.length === 0) { el.innerHTML = '<p style="color:var(--muted);font-size:.9rem">本月無交易記錄</p>'; return; }
  const map = {};
  for (const item of items) {
    if (!map[item.member]) map[item.member] = { income: 0, expense: 0 };
    map[item.member][item.type] += item.amount;
  }
  el.innerHTML = Object.entries(map).map(([name, v]) => `
    <div class="member-row">
      <span>${name}</span>
      <span>
        <span class="income-amt">+${fmt(v.income)}</span>&nbsp;
        <span class="expense-amt">-${fmt(v.expense)}</span>
      </span>
    </div>`).join('');
}

document.getElementById('prev-month').addEventListener('click', () => {
  state.dashboardAnchor = shiftAnchor(state.dashboardPeriod, state.dashboardAnchor, -1);
  loadDashboard();
});
document.getElementById('next-month').addEventListener('click', () => {
  state.dashboardAnchor = shiftAnchor(state.dashboardPeriod, state.dashboardAnchor, +1);
  loadDashboard();
});

document.querySelectorAll('.period-btn').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.period-btn').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    state.dashboardPeriod = btn.dataset.period;
    state.dashboardAnchor = defaultAnchor(state.dashboardPeriod);
    loadDashboard();
  });
});

// ── Transactions ──────────────────────────────────────────────────────────────

function escapeHtml(s) {
  return String(s ?? '')
    .replace(/&/g, '&amp;').replace(/</g, '&lt;')
    .replace(/>/g, '&gt;').replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

async function loadTransactions() {
  if (!state.config) return;
  const month  = document.getElementById('filter-month').value;
  const type   = document.getElementById('filter-type').value;
  const member = document.getElementById('filter-member').value;
  let url = '/api/transactions';
  if (month) url += '?month=' + month;
  let txns = await apiFetch(url);
  if (type)   txns = txns.filter(t => t.type === type);
  if (member) txns = txns.filter(t => t.member_id === parseInt(member));

  const tbody = document.getElementById('txn-tbody');
  const empty = document.getElementById('txn-empty');
  if (txns.length === 0) { tbody.innerHTML = ''; empty.style.display = 'block'; return; }
  empty.style.display = 'none';

  // Stash the loaded transactions on the tbody so cell editors can read them
  // by id without round-tripping the DOM.
  tbody._txns = {};
  for (const t of txns) tbody._txns[t.id] = t;

  tbody.innerHTML = txns.map(t => {
    const sign  = t.type === 'income' ? '+' : '-';
    const recur = t.is_recurring
      ? '<span class="recur-badge" title="由週期性規則自動產生">🔁</span> '
      : '';
    const subDisplay = t.subcategory_name
      ? escapeHtml(t.subcategory_name)
      : '<span class="muted-placeholder">—</span>';
    return `
    <tr data-id="${t.id}">
      <td class="cell editable" data-field="date"           title="點擊修改">${recur}${t.date}</td>
      <td class="cell editable" data-field="member_id"      title="點擊修改">${escapeHtml(t.member_name)}</td>
      <td class="cell editable" data-field="type"           title="點擊修改"><span class="badge badge-${t.type}">${t.type === 'income' ? '收入' : '支出'}</span></td>
      <td class="cell editable" data-field="category_id"    title="點擊修改">${escapeHtml(t.category_name)}</td>
      <td class="cell editable" data-field="subcategory_id" title="點擊修改 / 不選">${subDisplay}</td>
      <td class="cell editable amount-${t.type}" data-field="amount" title="點擊修改">${sign}${fmt(t.amount)}</td>
      <td class="cell editable note-cell" data-field="note" title="點擊修改">${escapeHtml(t.note || '')}</td>
      <td><button class="btn-danger" data-action="delete">刪除</button></td>
    </tr>`;
  }).join('');

  // Wire up delete + edit interactions.
  tbody.querySelectorAll('button[data-action="delete"]').forEach(btn => {
    btn.addEventListener('click', async () => {
      if (!confirm('確定要刪除這筆記錄？')) return;
      const id = btn.closest('tr').dataset.id;
      try {
        await apiFetch('/api/transactions/' + id, { method: 'DELETE' });
        loadTransactions();
      } catch (e) { alert(e.message); }
    });
  });
  tbody.querySelectorAll('.cell.editable').forEach(td => {
    td.addEventListener('click', () => enterCellEdit(td));
  });
}

// ── Inline cell editor ────────────────────────────────────────────────────────

function enterCellEdit(td) {
  if (td.classList.contains('editing')) return;
  const tr      = td.closest('tr');
  const id      = parseInt(tr.dataset.id);
  const field   = td.dataset.field;
  const tbody   = tr.parentElement;
  const txn     = tbody._txns[id];
  if (!txn) return;

  td.classList.add('editing');
  const original = td.innerHTML;

  let editorHtml = '';
  if (field === 'date') {
    editorHtml = `<input type="date" value="${txn.date}" />`;
  } else if (field === 'member_id') {
    editorHtml = `<select>${
      state.members.map(m =>
        `<option value="${m.id}" ${m.id === txn.member_id ? 'selected' : ''}>${escapeHtml(m.name)}</option>`
      ).join('')
    }</select>`;
  } else if (field === 'type') {
    editorHtml = `<select>
      <option value="expense" ${txn.type === 'expense' ? 'selected' : ''}>支出</option>
      <option value="income"  ${txn.type === 'income'  ? 'selected' : ''}>收入</option>
    </select>`;
  } else if (field === 'category_id') {
    const cats = txn.type === 'expense' ? state.expenseCategories : state.incomeCategories;
    editorHtml = `<select>${
      cats.map(c =>
        `<option value="${c.id}" ${c.id === txn.category_id ? 'selected' : ''}>${escapeHtml(c.name)}</option>`
      ).join('')
    }</select>`;
  } else if (field === 'subcategory_id') {
    const subs = state.subcategories.filter(s => s.category_id === txn.category_id);
    if (!subs.length) {
      td.classList.remove('editing');
      td.innerHTML = original;
      alert('此分類尚無子分類，請先到「分類管理 → 子分類管理」新增。');
      return;
    }
    editorHtml = `<select>
      <option value="" ${!txn.subcategory_id ? 'selected' : ''}>-- 不選 --</option>
      ${subs.map(s =>
        `<option value="${s.id}" ${s.id === txn.subcategory_id ? 'selected' : ''}>${escapeHtml(s.name)}</option>`
      ).join('')}
    </select>`;
  } else if (field === 'amount') {
    editorHtml = `<input type="number" min="1" step="1" value="${txn.amount}" />`;
  } else if (field === 'note') {
    editorHtml = `<input type="text" value="${escapeHtml(txn.note || '')}" />`;
  } else {
    td.classList.remove('editing'); return;
  }

  td.innerHTML = editorHtml;
  const inp = td.querySelector('input, select');
  inp.focus();
  if (inp.select) try { inp.select(); } catch {}

  let committed = false;

  const restore = () => {
    td.classList.remove('editing');
    td.innerHTML = original;
  };

  const commit = async () => {
    if (committed) return;
    committed = true;

    let raw = inp.value;
    let value;
    if (field === 'amount')                          value = parseFloat(raw);
    else if (field === 'member_id' ||
             field === 'category_id')                value = parseInt(raw);
    else if (field === 'subcategory_id')             value = raw === '' ? null : parseInt(raw);
    else                                              value = raw;

    // No-op shortcut: same value as before.
    const prev = txn[field];
    const same =
      value === prev ||
      (field === 'amount' && +value === +txn.amount) ||
      (field === 'subcategory_id' && (value || 0) === (prev || 0));
    if (same) { restore(); return; }
    if (field === 'amount' && (!value || value <= 0)) {
      alert('金額必須大於 0'); restore(); return;
    }
    if (field === 'date' && !value) {
      alert('日期不可為空'); restore(); return;
    }

    try {
      await apiFetch('/api/transactions/' + id, {
        method: 'PATCH',
        headers: { 'Content-Type': 'application/json' },
        body:    JSON.stringify({ [field]: value }),
      });
      // If the user changed type, the previously-chosen category might no
      // longer match. Reload from the server to keep displayed values honest.
      loadTransactions();
    } catch (e) {
      alert('儲存失敗：' + e.message);
      restore();
    }
  };

  inp.addEventListener('blur', commit);
  inp.addEventListener('keydown', e => {
    if (e.key === 'Enter')  { e.preventDefault(); inp.blur(); }
    if (e.key === 'Escape') { committed = true; restore(); }
  });
  // For <select>, also commit on change (some browsers don't fire blur cleanly).
  if (inp.tagName === 'SELECT') {
    inp.addEventListener('change', () => inp.blur());
  }
}

function refreshFilterMember() {
  const sel = document.getElementById('filter-member');
  const val = sel.value;
  sel.innerHTML = '<option value="">全部成員</option>' +
    state.members.map(m => `<option value="${m.id}">${m.name}</option>`).join('');
  sel.value = val;
}

document.getElementById('filter-month').value = currentMonth();
document.getElementById('filter-month').addEventListener('change', loadTransactions);
document.getElementById('filter-type').addEventListener('change',  loadTransactions);
document.getElementById('filter-member').addEventListener('change', loadTransactions);
document.getElementById('export-btn').addEventListener('click', () => {
  const month = document.getElementById('filter-month').value || currentMonth();
  window.location.href = '/api/export?month=' + month;
});

// ── Add Transaction ───────────────────────────────────────────────────────────

function refreshAddForm() {
  document.getElementById('txn-date').value = today();
  const memSel = document.getElementById('txn-member');
  memSel.innerHTML = '<option value="">-- 選擇成員 --</option>' +
    state.members.map(m => `<option value="${m.id}">${m.name}</option>`).join('');
  updateCategoryDropdown();
}

function updateCategoryDropdown() {
  const cats = state.selectedType === 'expense'
    ? state.expenseCategories : state.incomeCategories;
  const sel = document.getElementById('txn-category');
  sel.innerHTML = '<option value="">-- 選擇分類 --</option>' +
    cats.map(c => `<option value="${c.id}">${c.name}</option>`).join('');
  updateSubcategoryDropdown();
}

function updateSubcategoryDropdown() {
  const sel = document.getElementById('txn-subcategory');
  if (!sel) return;
  const catId = parseInt(document.getElementById('txn-category').value) || 0;
  const subs = catId ? state.subcategories.filter(s => s.category_id === catId) : [];
  sel.innerHTML = '<option value="">-- 不選 --</option>' +
    subs.map(s => `<option value="${s.id}">${s.name}</option>`).join('');
  sel.disabled = !catId;
}

document.querySelectorAll('.toggle-btn').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.toggle-btn').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    state.selectedType = btn.dataset.type;
    updateCategoryDropdown();
  });
});

document.getElementById('txn-category').addEventListener('change', updateSubcategoryDropdown);

// ── Calculator ────────────────────────────────────────────────────────────────
// Simple state machine: keep `prev` (committed left operand), `op` (pending
// binary op), and `display` (string the user is currently typing). On `=` we
// fold prev/op/display into a single number and surface it to the amount field.

const calc = {
  prev: null,        // number | null
  op:   null,        // '+' | '-' | '*' | '/' | null
  display: '0',
  justEvaluated: false,
};

const calcPanel    = document.getElementById('calc-panel');
const calcExprEl   = document.getElementById('calc-expr');
const calcValueEl  = document.getElementById('calc-value');
const amountInput  = document.getElementById('txn-amount');

function calcRender() {
  calcValueEl.textContent = calc.display;
  if (calc.prev !== null && calc.op) {
    const sym = { '+':'+', '-':'−', '*':'×', '/':'÷' }[calc.op] || calc.op;
    calcExprEl.textContent = `${calc.prev} ${sym}`;
  } else {
    calcExprEl.textContent = '';
  }
}

function calcSyncAmount() {
  const v = parseFloat(calc.display);
  if (Number.isFinite(v) && v >= 0) amountInput.value = v;
}

function calcInputDigit(d) {
  if (calc.justEvaluated) { calc.display = '0'; calc.justEvaluated = false; }
  calc.display = calc.display === '0' ? d : calc.display + d;
  calcRender(); calcSyncAmount();
}
function calcInputDot() {
  if (calc.justEvaluated) { calc.display = '0'; calc.justEvaluated = false; }
  if (!calc.display.includes('.')) calc.display += '.';
  calcRender();
}
function calcBack() {
  if (calc.justEvaluated) return calcClear();
  calc.display = calc.display.length > 1 ? calc.display.slice(0, -1) : '0';
  calcRender(); calcSyncAmount();
}
function calcClear() {
  calc.prev = null; calc.op = null;
  calc.display = '0'; calc.justEvaluated = false;
  calcRender(); calcSyncAmount();
}
function calcApply(prev, op, cur) {
  switch (op) {
    case '+': return prev + cur;
    case '-': return prev - cur;
    case '*': return prev * cur;
    case '/': return cur === 0 ? NaN : prev / cur;
  }
  return cur;
}
function calcOp(op) {
  const cur = parseFloat(calc.display);
  if (calc.prev === null) {
    calc.prev = cur;
  } else if (!calc.justEvaluated) {
    const r = calcApply(calc.prev, calc.op, cur);
    calc.prev = Number.isFinite(r) ? r : 0;
    calc.display = String(calc.prev);
  }
  calc.op = op;
  // Next digit press starts a fresh number, replacing the display.
  calc.justEvaluated = true;
  calcRender();
}
function calcEquals() {
  if (calc.prev === null || calc.op === null) return;
  const cur = parseFloat(calc.display);
  const r = calcApply(calc.prev, calc.op, cur);
  calc.display = Number.isFinite(r) ? String(r) : 'Error';
  calc.prev = null; calc.op = null;
  calc.justEvaluated = true;
  calcRender(); calcSyncAmount();
}

// Hook up keypad clicks.
document.querySelectorAll('#calc-panel .calc-key').forEach(btn => {
  btn.addEventListener('click', () => {
    const action = btn.dataset.action;
    if      (action === 'num')   calcInputDigit(btn.dataset.num);
    else if (action === 'dot')   calcInputDot();
    else if (action === 'op')    calcOp(btn.dataset.op);
    else if (action === 'eq')    calcEquals();
    else if (action === 'clear') calcClear();
    else if (action === 'back')  calcBack();
  });
});

// Show panel when user focuses the amount field; seed display from current value.
amountInput.addEventListener('focus', () => {
  calcPanel.style.display = 'block';
  const cur = parseFloat(amountInput.value);
  if (Number.isFinite(cur) && cur > 0) {
    calc.display = String(cur);
    calc.prev = null; calc.op = null; calc.justEvaluated = false;
    calcRender();
  }
});
// Mirror manual typing into the calculator state.
amountInput.addEventListener('input', () => {
  if (!amountInput.value) { calc.display = '0'; calc.justEvaluated = false; calcRender(); return; }
  calc.display = amountInput.value;
  calc.justEvaluated = false;
  calcRender();
});

// Toggle recurring options visibility.
const recurringChk      = document.getElementById('txn-recurring');
const recurringPanel    = document.getElementById('recurring-options');
const intervalSel       = document.getElementById('txn-interval');
const dateLabelHint     = document.getElementById('date-label-hint');

recurringChk.addEventListener('change', () => {
  recurringPanel.style.display = recurringChk.checked ? 'block' : 'none';
  dateLabelHint.textContent = recurringChk.checked ? '（起始日期）' : '（單筆記帳）';
});

document.getElementById('submit-txn').addEventListener('click', async () => {
  const memberSel      = document.getElementById('txn-member');
  const categorySel    = document.getElementById('txn-category');
  const subcategorySel = document.getElementById('txn-subcategory');
  const member_id      = parseInt(memberSel.value);
  const category_id    = parseInt(categorySel.value);
  const subcategory_id = parseInt(subcategorySel.value) || 0;
  const amount         = parseFloat(document.getElementById('txn-amount').value);
  const note           = document.getElementById('txn-note').value.trim();
  const date           = document.getElementById('txn-date').value;
  const isRecurring    = recurringChk.checked;

  if (!member_id)              { showMsg('add-msg', '請選擇成員', true); return; }
  if (!category_id)            { showMsg('add-msg', '請選擇分類', true); return; }
  if (!amount || amount <= 0)  { showMsg('add-msg', '請輸入有效金額', true); return; }
  if (!date)                   { showMsg('add-msg', '請選擇日期', true); return; }

  try {
    if (isRecurring) {
      const frequency     = intervalSel.value;
      const member_name   = memberSel.options[memberSel.selectedIndex].text;
      const category_name = categorySel.options[categorySel.selectedIndex].text;
      await apiFetch('/api/recurring', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body:    JSON.stringify({
          member_name, category_name,
          type: state.selectedType, amount, note,
          frequency,
          start_date: date,
        }),
      });
      showMsg('add-msg', '已建立週期性規則，將自動補上每次到期的記錄！');
    } else {
      await apiFetch('/api/transactions', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body:    JSON.stringify({
          member_id, category_id, subcategory_id,
          type: state.selectedType, amount, note, date
        }),
      });
      showMsg('add-msg', '新增成功！');
    }
    document.getElementById('txn-amount').value = '';
    document.getElementById('txn-note').value   = '';
    subcategorySel.value = '';
    recurringChk.checked = false;
    recurringPanel.style.display = 'none';
    dateLabelHint.textContent = '（單筆記帳）';
    calcClear();
  } catch (e) { showMsg('add-msg', e.message, true); }
});

// ── Members ───────────────────────────────────────────────────────────────────

function renderMembers() {
  const el = document.getElementById('members-list');
  if (state.members.length === 0) {
    el.innerHTML = '<p style="color:var(--muted);font-size:.9rem">尚無成員，請新增</p>';
    return;
  }
  el.innerHTML = state.members.map(m => `
    <div class="tag"><span>${m.name}</span><button data-id="${m.id}" title="刪除">✕</button></div>
  `).join('');
  el.querySelectorAll('button').forEach(btn => {
    btn.addEventListener('click', async () => {
      if (!confirm(`確定要刪除成員「${btn.previousElementSibling.textContent}」？`)) return;
      try {
        await apiFetch('/api/members/' + btn.dataset.id, { method: 'DELETE' });
        await loadAll();
        renderMembers();
        refreshFilterMember();
      } catch (e) { showMsg('add-member-msg', e.message, true); }
    });
  });
}

document.getElementById('add-member-btn').addEventListener('click', async () => {
  const name = document.getElementById('new-member-name').value.trim();
  if (!name) { showMsg('add-member-msg', '請輸入姓名', true); return; }
  try {
    await apiFetch('/api/members', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ name }),
    });
    document.getElementById('new-member-name').value = '';
    showMsg('add-member-msg', '新增成功！');
    await loadAll();
    renderMembers();
    refreshFilterMember();
  } catch (e) { showMsg('add-member-msg', e.message, true); }
});

// ── Categories ────────────────────────────────────────────────────────────────

function renderCategories() {
  renderCatList('expense-cats', state.expenseCategories);
  renderCatList('income-cats',  state.incomeCategories);
  renderSubcategoryManager();
}

function renderSubcategoryManager() {
  const parentSel = document.getElementById('sub-cat-parent');
  if (!parentSel) return;
  const all = [...state.expenseCategories, ...state.incomeCategories];
  const previous = parentSel.value;
  parentSel.innerHTML = '<option value="">-- 選擇分類 --</option>' +
    all.map(c => `<option value="${c.id}">${c.name}（${c.type === 'expense' ? '支出' : '收入'}）</option>`).join('');
  if (previous && all.some(c => String(c.id) === previous)) parentSel.value = previous;
  renderSubsForSelected();
}

function renderSubsForSelected() {
  const catId = parseInt(document.getElementById('sub-cat-parent').value) || 0;
  const el = document.getElementById('sub-list');
  if (!catId) {
    el.innerHTML = '<p style="color:var(--muted);font-size:.9rem">請先選擇分類</p>';
    return;
  }
  const subs = state.subcategories.filter(s => s.category_id === catId);
  if (!subs.length) {
    el.innerHTML = '<p style="color:var(--muted);font-size:.9rem">此分類尚無子分類</p>';
    return;
  }
  el.innerHTML = subs.map(s => `
    <div class="tag"><span>${escapeHtml(s.name)}</span><button data-id="${s.id}" title="刪除">✕</button></div>
  `).join('');
  el.querySelectorAll('button').forEach(btn => {
    btn.addEventListener('click', async () => {
      if (!confirm(`確定要刪除子分類「${btn.previousElementSibling.textContent}」？`)) return;
      try {
        await apiFetch('/api/subcategories/' + btn.dataset.id, { method: 'DELETE' });
        await loadAll();
        renderSubcategoryManager();
      } catch (e) { showMsg('add-sub-msg', e.message, true); }
    });
  });
}

document.getElementById('sub-cat-parent').addEventListener('change', renderSubsForSelected);

document.getElementById('add-sub-btn').addEventListener('click', async () => {
  const catId = parseInt(document.getElementById('sub-cat-parent').value) || 0;
  const name  = document.getElementById('new-sub-name').value.trim();
  if (!catId) { showMsg('add-sub-msg', '請選擇分類', true); return; }
  if (!name)  { showMsg('add-sub-msg', '請輸入子分類名稱', true); return; }
  try {
    await apiFetch('/api/subcategories', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ category_id: catId, name }),
    });
    document.getElementById('new-sub-name').value = '';
    showMsg('add-sub-msg', '已新增');
    await loadAll();
    renderSubcategoryManager();
    updateSubcategoryDropdown();
  } catch (e) { showMsg('add-sub-msg', e.message, true); }
});

function renderCatList(elId, cats) {
  const el = document.getElementById(elId);
  if (cats.length === 0) { el.innerHTML = '<p style="color:var(--muted);font-size:.9rem">尚無分類</p>'; return; }
  el.innerHTML = cats.map(c => `
    <div class="tag"><span>${c.name}</span><button data-id="${c.id}" title="刪除">✕</button></div>
  `).join('');
  el.querySelectorAll('button').forEach(btn => {
    btn.addEventListener('click', async () => {
      if (!confirm(`確定要刪除分類「${btn.previousElementSibling.textContent}」？`)) return;
      try {
        await apiFetch('/api/categories/' + btn.dataset.id, { method: 'DELETE' });
        showMsg('add-cat-msg', '已刪除');
        await loadAll();
        renderCategories();
        updateCategoryDropdown();
      } catch (e) { showMsg('add-cat-msg', e.message, true); }
    });
  });
}

document.getElementById('add-cat-btn').addEventListener('click', async () => {
  const name = document.getElementById('new-cat-name').value.trim();
  const type = document.getElementById('new-cat-type').value;
  if (!name) { showMsg('add-cat-msg', '請輸入分類名稱', true); return; }
  try {
    await apiFetch('/api/categories', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ name, type }),
    });
    document.getElementById('new-cat-name').value = '';
    showMsg('add-cat-msg', '新增成功！');
    await loadAll();
    renderCategories();
    updateCategoryDropdown();
  } catch (e) { showMsg('add-cat-msg', e.message, true); }
});

// ── Recurring view ────────────────────────────────────────────────────────────

async function loadRecurring() {
  if (!state.config) return;
  state.recurring = await apiFetch('/api/recurring');
  renderRecurring();
}

// Day-of-week (zh-TW) for the rule's anchor date.
function startDayLabel(rule) {
  if (!rule.start_date) return '';
  const d = new Date(rule.start_date + 'T12:00:00');
  return ['週日','週一','週二','週三','週四','週五','週六'][d.getDay()];
}

function intervalLabel(rule) {
  switch (rule.frequency) {
    case 'weekly':  return `每週 ${startDayLabel(rule)}`;
    case 'monthly': {
      const day = parseInt((rule.start_date || '').slice(8, 10)) || 1;
      return `每月 ${day} 日`;
    }
    case 'yearly':  return '每年同日';
    default:        return rule.frequency;
  }
}

function renderRecurring() {
  const el = document.getElementById('recurring-list');
  if (!state.recurring.length) {
    el.innerHTML = '<div class="empty-state">尚未建立任何週期性記帳規則。<br>'
      + '到「新增記帳」勾選「設為週期性」即可建立。</div>';
    return;
  }
  el.innerHTML = state.recurring.map(r => `
    <div class="recurring-row">
      <div>
        <div>
          <span class="badge badge-${r.type}">${r.type === 'income' ? '收入' : '支出'}</span>
          <strong>${r.category_name}</strong> · ${r.member_name} · ${fmt(r.amount)}
        </div>
        <div class="recurring-meta">
          ${intervalLabel(r)}　起始：${r.start_date}　最後處理月份：${r.last_processed_month || '尚未執行'}
          ${r.note ? `　備註：${r.note}` : ''}
        </div>
      </div>
      <button class="btn-danger" data-id="${r.id}">刪除</button>
    </div>`).join('');

  el.querySelectorAll('.btn-danger').forEach(btn => {
    btn.addEventListener('click', async () => {
      if (!confirm('刪除此規則（不會影響已產生的交易）？')) return;
      try {
        await apiFetch('/api/recurring/' + btn.dataset.id, { method: 'DELETE' });
        loadRecurring();
      } catch (e) { alert(e.message); }
    });
  });
}

// ── Settings view ─────────────────────────────────────────────────────────────

async function loadSettingsView() {
  // Current config info
  const info = document.getElementById('current-config-info');
  if (state.config) {
    info.innerHTML =
      `<div><strong>${state.config.name}</strong>（家庭：${state.config.family_name}）</div>` +
      `<div class="hint" style="margin-top:4px;word-break:break-all">${state.config.path || ''}</div>`;
  } else {
    info.textContent = '尚未載入設定檔';
  }

  // Available configs dropdown
  try {
    const list = await apiFetch('/api/config/list');
    const sel  = document.getElementById('config-select');
    if (list.length === 0) {
      sel.innerHTML = '<option value="">（尚無設定檔）</option>';
    } else {
      sel.innerHTML = list.map(n => `<option value="${n}">${n}</option>`).join('');
      if (state.config) sel.value = state.config.name;
    }
  } catch (e) { console.error(e); }

  // Edit fields
  document.getElementById('edit-family-name').value = state.config?.family_name || '';
  document.getElementById('edit-excel-path').value  = state.config?.excel_path  || '';

  // Disable edit card when no config loaded
  const editCard = document.getElementById('config-edit-card');
  editCard.style.opacity      = state.config ? '1' : '.5';
  editCard.style.pointerEvents = state.config ? 'auto' : 'none';
}

document.getElementById('load-config-btn').addEventListener('click', async () => {
  const name = document.getElementById('config-select').value;
  if (!name) { showMsg('load-config-msg', '請先選擇設定檔', true); return; }
  try {
    await apiFetch('/api/config/load', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ name }),
    });
    showMsg('load-config-msg', '已載入');
    await initAfterConfigChange();
  } catch (e) { showMsg('load-config-msg', e.message, true); }
});

document.getElementById('create-config-btn').addEventListener('click', async () => {
  const name = document.getElementById('new-config-name').value.trim();
  const path = document.getElementById('new-config-path').value.trim();
  if (!name && !path) { showMsg('create-config-msg', '請輸入名稱或路徑', true); return; }
  try {
    await apiFetch('/api/config/new', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ name, path }),
    });
    document.getElementById('new-config-name').value = '';
    document.getElementById('new-config-path').value = '';
    showMsg('create-config-msg', '已建立並載入');
    await initAfterConfigChange();
  } catch (e) { showMsg('create-config-msg', e.message, true); }
});

document.getElementById('browse-new-config-btn').addEventListener('click', async () => {
  try {
    const initial = document.getElementById('new-config-path').value || '';
    const { path } = await apiFetch('/api/dialog/folder', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ title: '選擇設定檔儲存位置', initial }),
    });
    if (path) document.getElementById('new-config-path').value = path;
  } catch (e) { showMsg('create-config-msg', e.message, true); }
});

// Browse buttons (call backend native dialogs).
document.getElementById('browse-config-btn').addEventListener('click', async () => {
  try {
    const { path } = await apiFetch('/api/dialog/file', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ title: '選擇設定檔 (.json)',
                                filter_desc: 'JSON 設定檔', filter_glob: '*.json' }),
    });
    if (!path) return;
    await apiFetch('/api/config/load_path', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ path }),
    });
    showMsg('load-config-msg', '已載入：' + path);
    await initAfterConfigChange();
  } catch (e) { showMsg('load-config-msg', e.message, true); }
});

document.getElementById('browse-excel-btn').addEventListener('click', async () => {
  try {
    const initial = document.getElementById('edit-excel-path').value || '';
    const { path } = await apiFetch('/api/dialog/folder', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ title: '選擇 Excel 匯出資料夾', initial }),
    });
    if (path) document.getElementById('edit-excel-path').value = path;
  } catch (e) { showMsg('save-settings-msg', e.message, true); }
});

document.getElementById('import-existing-btn').addEventListener('click', async () => {
  if (!confirm('將遞迴掃描 Excel 路徑下所有 .xlsx 檔案並匯入交易，繼續？')) return;
  try {
    const r = await apiFetch('/api/import-existing', { method: 'POST' });
    if (r.imported > 0) {
      showMsg('import-existing-msg', `已匯入 ${r.imported} 筆交易（共掃描 ${r.scanned_files} 個 xlsx 檔）`);
    } else if (r.scanned_files === 0) {
      showMsg('import-existing-msg', '路徑下找不到任何 .xlsx 檔案，請確認路徑是否正確。', true);
    } else {
      showMsg('import-existing-msg',
        `掃到 ${r.scanned_files} 個 xlsx 但無法解析出交易（檔案需是本系統匯出的格式：sheet1 的欄位為 日期/成員/類型/分類/金額/備註）。`,
        true);
    }
    await loadAll();
  } catch (e) { showMsg('import-existing-msg', e.message, true); }
});

document.getElementById('save-settings-btn').addEventListener('click', async () => {
  const family_name = document.getElementById('edit-family-name').value.trim();
  const excel_path  = document.getElementById('edit-excel-path').value.trim();
  const pathWasEmpty = !state.config?.excel_path;
  try {
    await apiFetch('/api/config', {
      method: 'PATCH',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ family_name, excel_path }),
    });
    if (state.config) {
      state.config.family_name = family_name || '家庭記帳';
      state.config.excel_path  = excel_path;
    }
    showMsg('save-settings-msg', '已儲存');
    updateConfigUiState();

    // First time setting excel_path: if existing xlsx files are found and the
    // DB has no transactions yet, offer to auto-import.
    if (pathWasEmpty && excel_path) {
      try {
        const [files, txns] = await Promise.all([
          apiFetch('/api/excel/files'),
          apiFetch('/api/transactions'),
        ]);
        if (files.length > 0 && txns.length === 0
            && confirm(`偵測到匯出路徑下已有 ${files.length} 個 Excel 檔案，是否將其中的交易自動匯入？`)) {
          const r = await apiFetch('/api/import-existing', { method: 'POST' });
          if (r.imported > 0) {
            showMsg('save-settings-msg', `已自動匯入 ${r.imported} 筆交易`);
          } else {
            showMsg('save-settings-msg',
              `掃到 ${r.scanned_files} 個 xlsx 但無法解析。請至「設定 → 從現有 Excel 匯入」查看說明。`,
              true);
          }
          await loadAll();
        }
      } catch {}
    }
  } catch (e) { showMsg('save-settings-msg', e.message, true); }
});

// ── Init flow ─────────────────────────────────────────────────────────────────

async function initAfterConfigChange() {
  await loadConfig();
  await loadAll();
  refreshFilterMember();
  refreshAddForm();
  loadSettingsView();
  updateConfigUiState();
  if (state.config && state.currentView !== 'settings') loadDashboard();
}

async function init() {
  await loadConfig();
  const ready = state.config && state.config.excel_path;
  if (ready) {
    await loadAll();
    refreshFilterMember();
    refreshAddForm();
    navigate('dashboard');
  } else {
    if (state.config) await loadAll();  // so settings page can pre-fill
    navigate('settings');
  }
}

init().catch(err => {
  console.error('Init error:', err);
  alert('初始化失敗：' + err.message);
});
