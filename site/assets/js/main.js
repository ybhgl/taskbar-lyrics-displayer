// 主题三态切换：跟随系统 → 浅色 → 深色（首帧主题由 <head> 内联脚本同步设定）
const themeToggle = document.getElementById('themeToggle');
const root = document.documentElement;
const systemLight = matchMedia('(prefers-color-scheme: light)');

const themeLabels = { system: '跟随系统', light: '浅色', dark: '深色' };
const themeOrder = ['system', 'light', 'dark'];

function applyThemeMode(mode) {
  const resolved = mode === 'system' ? (systemLight.matches ? 'light' : 'dark') : mode;
  root.dataset.themeMode = mode;
  root.dataset.theme = resolved;
  if (mode === 'system') localStorage.removeItem('theme');
  else localStorage.setItem('theme', mode);
  if (themeToggle) {
    themeToggle.title = themeToggle.ariaLabel = `主题：${themeLabels[mode]}（点击切换）`;
  }
}

if (themeToggle) {
  themeToggle.addEventListener('click', () => {
    const current = root.dataset.themeMode || 'system';
    applyThemeMode(themeOrder[(themeOrder.indexOf(current) + 1) % themeOrder.length]);
  });
}

systemLight.addEventListener('change', () => {
  if (root.dataset.themeMode === 'system') {
    root.dataset.theme = systemLight.matches ? 'light' : 'dark';
  }
});

applyThemeMode(root.dataset.themeMode || 'system');

// 移动端导航：汉堡按钮开合下拉面板，点链接或外部自动收起
const navBurger = document.getElementById('navBurger');
const navMenu = document.querySelector('.nav');
if (navBurger && navMenu) {
  navBurger.addEventListener('click', e => {
    e.stopPropagation();
    const open = navMenu.classList.toggle('open');
    navBurger.setAttribute('aria-expanded', String(open));
  });
  navMenu.addEventListener('click', e => {
    if (e.target.closest('a')) {
      navMenu.classList.remove('open');
      navBurger.setAttribute('aria-expanded', 'false');
    }
  });
  document.addEventListener('click', e => {
    if (!e.target.closest('.nav') && !e.target.closest('.nav-burger')) {
      navMenu.classList.remove('open');
      navBurger.setAttribute('aria-expanded', 'false');
    }
  });
}

// 头部滚动态：下滑超过阈值后添加边界与移动端浮岛收缩态
const header = document.getElementById('siteHeader');
function updateHeaderState() {
  if (!header) return;
  header.classList.toggle('scrolled', scrollY > 8);
  header.classList.toggle('shrunk', scrollY > 120);
  if (navMenu && navMenu.classList.contains('open')) {
    navMenu.classList.remove('open');
    navBurger?.setAttribute('aria-expanded', 'false');
  }
}
addEventListener('scroll', updateHeaderState, { passive: true });
updateHeaderState();

// 返回顶部：滚动超过一定距离出现，外圈圆环指示进度
const backToTop = document.getElementById('backToTop');
const ringProgress = document.getElementById('ringProgress');
const RING_LEN = 2 * Math.PI * 21;

function updateBackToTop() {
  if (!backToTop || !ringProgress) return;
  const max = document.documentElement.scrollHeight - innerHeight;
  const progress = max > 0 ? Math.min(scrollY / max, 1) : 0;
  ringProgress.style.strokeDashoffset = RING_LEN * (1 - progress);
  backToTop.classList.toggle('visible', scrollY > innerHeight * 0.6);
}

addEventListener('scroll', updateBackToTop, { passive: true });
updateBackToTop();

if (backToTop) {
  backToTop.addEventListener('click', () => {
    const smooth = !matchMedia('(prefers-reduced-motion: reduce)').matches;
    scrollTo({ top: 0, behavior: smooth ? 'smooth' : 'auto' });
  });
}

// GitHub API 响应缓存（30 分钟），避免频繁刷新触发未认证限流
function ghCacheGet(key) {
  try {
    const raw = localStorage.getItem(key);
    if (!raw) return null;
    const { time, data } = JSON.parse(raw);
    return Date.now() - time < 30 * 60 * 1000 ? data : null;
  } catch { return null; }
}
function ghCacheSet(key, data) {
  try { localStorage.setItem(key, JSON.stringify({ time: Date.now(), data })); } catch { /* 隐私模式忽略 */ }
}

// 动态获取最新 Release 版本号（首页存在对应占位元素时填充）
{
  const cacheKey = 'gh-latest-release-ybhgl';
  const showVersion = data => {
    const span = document.getElementById('latestVersion');
    const wrap = document.getElementById('heroVersion');
    if (!data.tag_name || !span || !wrap) return;
    span.textContent = data.tag_name;
    wrap.hidden = false;
  };
  const cached = ghCacheGet(cacheKey);
  if (cached) {
    showVersion(cached);
  } else if (document.getElementById('heroVersion')) {
    fetch('https://api.github.com/repos/ybhgl/taskbar-lyrics-displayer/releases/latest')
      .then(r => (r.ok ? r.json() : Promise.reject(r.status)))
      .then(data => { ghCacheSet(cacheKey, data); showVersion(data); })
      .catch(() => {});
  }
}

// 入场观察器（保留顶层 io 供 releases.js 等子页面复用）
const io = new IntersectionObserver(entries => {
  for (const e of entries) {
    if (e.isIntersecting) {
      e.target.classList.add('visible');
      io.unobserve(e.target);
    }
  }
}, { threshold: 0.1 });

document.querySelectorAll('.reveal').forEach(el => io.observe(el));
