// 首页交互模块：
// 1. 四种展示模式实机截图切换
// 2. Bento 卡片静音微录屏切换与视口内自动播放控制
(function () {
  'use strict';

  const reduceMotion = matchMedia('(prefers-reduced-motion: reduce)').matches;

  /* =========================================================================
     1. 四种展示模式实机舞台切换
     ========================================================================= */
  const modeStageButtons = Array.from(document.querySelectorAll('[data-stage-mode]'));
  const modeStageMedia = document.getElementById('modeStageMedia');
  const modeStageImg = document.getElementById('modeStageImg');
  const modeStageDetail = document.getElementById('modeStageDetail');
  const modeStageTitle = document.getElementById('modeStageTitle');
  const modeStageDesc = document.getElementById('modeStageDesc');

  if (modeStageButtons.length && modeStageImg) {
    const MODE_ITEMS = {
      embedded: {
        src: 'assets/media/desktop.png',
        alt: '内嵌模式：歌词、专辑封面、音频频谱与资源监视原生融入 Windows 11 任务栏',
        title: '内嵌任务栏模式',
        desc: '贴近 Windows 11 原生视觉，自动识别任务栏安全空闲区并避开系统按钮与小组件，支持上、下、左、右四边布局与竖排歌词。',
        detail: true
      },
      immersive: {
        src: 'assets/media/immersive.png',
        alt: '沉浸模式：覆盖整条任务栏并居中显示歌词与完整控制中心',
        title: '沉浸模式控制中心',
        desc: '覆盖整条任务栏并居中呈现歌词、播放控制、伴听宠物与频谱；鼠标停留在控件以外时自动淡出，随时把空间还给系统任务栏。',
        detail: false
      },
      dockTop: {
        src: 'assets/media/dock-top.png',
        alt: '顶部 Dock 模式：通过 Windows AppBar 在屏幕顶部独立停靠歌词、频谱与系统监控栏',
        title: '顶部 Dock 工作区',
        desc: '通过 Windows AppBar 协议协商独立工作区，不依赖系统任务栏，最大化窗口也不会遮挡歌词、频谱与系统资源监控。',
        detail: false
      },
      dockBottom: {
        src: 'assets/media/dock-bottom.png',
        alt: '底部 Dock 模式：屏幕底部的独立歌词与资源监控栏',
        title: '底部 Dock 工作区',
        desc: '将独立的音乐工作区停靠在屏幕底部，可与多显示器独立配置搭配使用，每台屏幕保持各自顺手的形态。',
        detail: false
      },
      floating: {
        src: 'assets/img/feature-toast.png',
        alt: '桌面悬浮与切歌浮窗：半透明磨砂切歌浮窗与可自由叠加的动态背景效果',
        title: '桌面悬浮与切歌浮窗',
        desc: '不依赖任务栏，支持透明歌词条、贴边折叠为灵动岛的胶囊，以及支持景深模糊、弹簧滚动与点击跳转进度的多行歌词面板；切歌浮窗支持六方位停靠、倒计时进度条与可选悬停切歌控制。',
        detail: false
      }
    };

    let stageSeq = 0;
    modeStageButtons.forEach(btn => {
      btn.addEventListener('click', async () => {
        const key = btn.dataset.stageMode;
        const item = MODE_ITEMS[key];
        if (!item) return;
        const seq = ++stageSeq;
        modeStageButtons.forEach(b => b.setAttribute('aria-pressed', String(b === btn)));
        modeStageMedia.classList.add('is-swapping');

        const loader = new Image();
        loader.src = item.src;
        try {
          await loader.decode();
        } catch {
          // 忽略解码异常，直接回退赋值
        }
        if (seq !== stageSeq) return;
        modeStageImg.src = item.src;
        modeStageImg.alt = item.alt;
        if (modeStageTitle) modeStageTitle.textContent = item.title;
        if (modeStageDesc) modeStageDesc.textContent = item.desc;
        if (modeStageDetail) modeStageDetail.hidden = !item.detail;
        modeStageMedia.classList.remove('is-swapping');
      });
    });
  }

  /* =========================================================================
     2. Bento 歌词特效静音微录屏切换
     ========================================================================= */
  const clipVideo = document.getElementById('bentoLyricVideo');
  const clipButtons = Array.from(document.querySelectorAll('[data-clip]'));
  const clipToggleBtn = document.getElementById('bentoVideoToggle');

  if (clipVideo && clipButtons.length) {
    const CLIPS = {
      lyrics: { src: 'assets/media/lyrics.mp4', label: '逐字高亮与双行歌词录屏' },
      stardust: { src: 'assets/media/stardust.mp4', label: '星尘跟唱粒子特效录屏' },
      underline: { src: 'assets/media/underline.mp4', label: '笔触下划线特效录屏' },
      translation: { src: 'assets/media/translation.mp4', label: '外文原文与中文翻译录屏' }
    };

    let userPaused = reduceMotion;
    let videoVisible = false;

    function syncVideoToggleLabel() {
      if (!clipToggleBtn) return;
      clipToggleBtn.textContent = clipVideo.paused ? '播放演示' : '暂停';
    }

    function tryPlayClip() {
      if (userPaused || !videoVisible || document.hidden) return;
      clipVideo.muted = true;
      clipVideo.play().catch(() => {});
    }

    clipVideo.addEventListener('play', syncVideoToggleLabel);
    clipVideo.addEventListener('pause', syncVideoToggleLabel);

    clipButtons.forEach(btn => {
      btn.addEventListener('click', () => {
        if (btn.getAttribute('aria-pressed') === 'true') return;
        const clip = CLIPS[btn.dataset.clip];
        if (!clip) return;
        clipButtons.forEach(b => b.setAttribute('aria-pressed', String(b === btn)));
        clipVideo.pause();
        clipVideo.src = clip.src;
        clipVideo.setAttribute('aria-label', clip.label);
        clipVideo.load();
        userPaused = false;
        clipVideo.addEventListener('loadeddata', () => {
          if (!reduceMotion) tryPlayClip();
        }, { once: true });
      });
    });

    if (clipToggleBtn) {
      clipToggleBtn.addEventListener('click', () => {
        if (clipVideo.paused) {
          userPaused = false;
          clipVideo.muted = true;
          clipVideo.play().catch(() => {});
        } else {
          userPaused = true;
          clipVideo.pause();
        }
      });
    }

    const clipObserver = new IntersectionObserver(entries => {
      videoVisible = entries[0].isIntersecting;
      if (videoVisible) tryPlayClip();
      else clipVideo.pause();
    }, { threshold: 0.25 });
    clipObserver.observe(clipVideo);

    document.addEventListener('visibilitychange', () => {
      if (document.hidden) clipVideo.pause();
      else tryPlayClip();
    });

    syncVideoToggleLabel();
  }
})();
