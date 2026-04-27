const API = '';

// ── Helpers ───────────────────────────────────────────────────────────────────

function fmt(n) {
  return '$' + Number(n).toLocaleString('zh-TW', { minimumFractionDigits: 0 });
}
function today()        { return new Date().toISOString().slice(0, 10); }
function currentMonth() { return new Date().toISOString().slice(0, 7); }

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
  config: null,                   // { name, family_name, excel_path } | null
  dashboardMonth: currentMonth(),
  members: [],
  expenseCategories: [],
  incomeCategories: [],
  selectedType: 'expense',
  currentView: 'dashboard',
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
    family_name: data.family_name,
    excel_path:  data.excel_path,
  } : null;
}

async function loadAll() {
  if (!state.config) {
    state.members = [];
    state.expenseCategories = [];
    state.incomeCategories  = [];
    return;
  }
  const [members, cats] = await Promise.all([
    apiFetch('/api/members'),
    apiFetch('/api/categories'),
  ]);
  state.members = members;
  state.expenseCategories = cats.filter(c => c.type === 'expense');
  state.incomeCategories  = cats.filter(c => c.type === 'income');
}

// ── Dashboard ─────────────────────────────────────────────────────────────────

async function loadDashboard() {
  if (!state.config) return;
  const month   = state.dashboardMonth;
  const summary = await apiFetch('/api/summary?month=' + month);

  document.getElementById('current-month-label').textContent =
    month.replace('-', ' 年 ') + ' 月';
  document.getElementById('total-income').textContent  = fmt(summary.total_income);
  document.getElementById('total-expense').textContent = fmt(summary.total_expense);
  const surplusEl = document.getElementById('total-surplus');
  surplusEl.textContent = fmt(summary.surplus);
  surplusEl.style.color = summary.surplus >= 0 ? 'var(--green)' : 'var(--red)';

  renderExpenseBreakdown(summary.by_category || []);
  renderMemberBreakdown(summary.by_member || []);
}

function renderExpenseBreakdown(items) {
  const expItems = items.filter(i => i.type === 'expense');
  const max = expItems.reduce((m, i) => Math.max(m, i.amount), 0) || 1;
  const el  = document.getElementById('expense-breakdown');
  if (expItems.length === 0) { el.innerHTML = '<p style="color:var(--muted);font-size:.9rem">本月無支出記錄</p>'; return; }
  el.innerHTML = expItems.map(item => `
    <div class="breakdown-row">
      <div class="breakdown-label">
        <span>${item.category}</span><span>${fmt(item.amount)}</span>
      </div>
      <div class="bar-track">
        <div class="bar-fill bar-expense" style="width:${(item.amount / max * 100).toFixed(1)}%"></div>
      </div>
    </div>`).join('');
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
  const d = new Date(state.dashboardMonth + '-01');
  d.setMonth(d.getMonth() - 1);
  state.dashboardMonth = d.toISOString().slice(0, 7);
  loadDashboard();
});
document.getElementById('next-month').addEventListener('click', () => {
  const d = new Date(state.dashboardMonth + '-01');
  d.setMonth(d.getMonth() + 1);
  state.dashboardMonth = d.toISOString().slice(0, 7);
  loadDashboard();
});

// ── Transactions ──────────────────────────────────────────────────────────────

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

  tbody.innerHTML = txns.map(t => `
    <tr>
      <td>${t.date}</td>
      <td>${t.member_name}</td>
      <td><span class="badge badge-${t.type}">${t.type === 'income' ? '收入' : '支出'}</span></td>
      <td>${t.category_name}</td>
      <td class="amount-${t.type}">${t.type === 'income' ? '+' : '-'}${fmt(t.amount)}</td>
      <td>${t.note || ''}</td>
      <td><button class="btn-danger" data-id="${t.id}">刪除</button></td>
    </tr>`).join('');

  tbody.querySelectorAll('.btn-danger').forEach(btn => {
    btn.addEventListener('click', async () => {
      if (!confirm('確定要刪除這筆記錄？')) return;
      try {
        await apiFetch('/api/transactions/' + btn.dataset.id, { method: 'DELETE' });
        loadTransactions();
      } catch (e) { alert(e.message); }
    });
  });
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
}

document.querySelectorAll('.toggle-btn').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.toggle-btn').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    state.selectedType = btn.dataset.type;
    updateCategoryDropdown();
  });
});

document.getElementById('submit-txn').addEventListener('click', async () => {
  const member_id   = parseInt(document.getElementById('txn-member').value);
  const category_id = parseInt(document.getElementById('txn-category').value);
  const amount      = parseFloat(document.getElementById('txn-amount').value);
  const note        = document.getElementById('txn-note').value.trim();
  const date        = document.getElementById('txn-date').value;

  if (!member_id)              { showMsg('add-msg', '請選擇成員', true); return; }
  if (!category_id)            { showMsg('add-msg', '請選擇分類', true); return; }
  if (!amount || amount <= 0)  { showMsg('add-msg', '請輸入有效金額', true); return; }
  if (!date)                   { showMsg('add-msg', '請選擇日期', true); return; }

  try {
    await apiFetch('/api/transactions', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ member_id, category_id, type: state.selectedType, amount, note, date }),
    });
    showMsg('add-msg', '新增成功！');
    document.getElementById('txn-amount').value = '';
    document.getElementById('txn-note').value   = '';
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
}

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

// ── Settings view ─────────────────────────────────────────────────────────────

async function loadSettingsView() {
  // Current config info
  const info = document.getElementById('current-config-info');
  info.textContent = state.config
    ? `${state.config.name}（家庭：${state.config.family_name}）`
    : '尚未載入設定檔';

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
  if (!name) { showMsg('create-config-msg', '請輸入名稱', true); return; }
  try {
    await apiFetch('/api/config/new', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body:    JSON.stringify({ name }),
    });
    document.getElementById('new-config-name').value = '';
    showMsg('create-config-msg', '已建立並載入');
    await initAfterConfigChange();
  } catch (e) { showMsg('create-config-msg', e.message, true); }
});

document.getElementById('save-settings-btn').addEventListener('click', async () => {
  const family_name = document.getElementById('edit-family-name').value.trim();
  const excel_path  = document.getElementById('edit-excel-path').value.trim();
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
