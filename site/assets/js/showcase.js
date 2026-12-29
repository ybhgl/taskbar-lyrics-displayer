(function () {
  'use strict';

  /* =========================================================================
     1. 截图灯箱（支持连续翻页、键盘左右键导航与单图特写打开）
     ========================================================================= */
  const dialog = document.getElementById('screenshotDialog');
  const dialogImg = document.getElementById('screenshotFullImage');
  const dialogTitle = document.getElementById('screenshotDialogTitle');
  const dialogCounter = document.getElementById('screenshotDialogCounter');
  const dialogDesc = document.getElementById('screenshotDialogDesc');
  const dialogOriginal = document.getElementById('screenshotOriginal');
  const prevBtn = document.getElementById('screenshotPrev');
  const nextBtn = document.getElementById('screenshotNext');

  const galleryLinks = Array.from(document.querySelectorAll('[data-lightbox-item]'));
  const soloLinks = Array.from(document.querySelectorAll('[data-lightbox-solo]'));
  const galleryItems = galleryLinks.map(link => {
    const img = link.querySelector('img');
    return {
      src: link.getAttribute('href'),
      title: link.dataset.title || '',
      description: link.dataset.description || '',
      alt: img ? img.alt : (link.dataset.title || '')
    };
  });

  let activeIndex = -1;

  function showLightboxItem(item, index, total) {
    if (!dialog || !dialogImg) return;
    dialogImg.src = item.src;
    dialogImg.alt = item.alt;
    if (dialogTitle) dialogTitle.textContent = item.title;
    if (dialogDesc) dialogDesc.textContent = item.description;
    if (dialogOriginal) dialogOriginal.href = item.src;

    const multi = total > 1 && index >= 0;
    if (dialogCounter) {
      dialogCounter.hidden = !multi;
      if (multi) dialogCounter.textContent = `${index + 1} / ${total}`;
    }
    if (prevBtn) prevBtn.hidden = !multi;
    if (nextBtn) nextBtn.hidden = !multi;

    if (!dialog.open) dialog.showModal();
  }

  function stepLightbox(delta) {
    if (activeIndex < 0 || galleryItems.length < 2) return;
    activeIndex = (activeIndex + delta + galleryItems.length) % galleryItems.length;
    showLightboxItem(galleryItems[activeIndex], activeIndex, galleryItems.length);
  }

  if (dialog) {
    galleryLinks.forEach((link, idx) => {
      link.addEventListener('click', event => {
        event.preventDefault();
        activeIndex = idx;
        showLightboxItem(galleryItems[idx], idx, galleryItems.length);
      });
    });

    soloLinks.forEach(link => {
      link.addEventListener('click', event => {
        event.preventDefault();
        const img = link.querySelector('img');
        activeIndex = -1;
        showLightboxItem({
          src: link.getAttribute('href'),
          title: link.dataset.title || '',
          description: link.dataset.description || '',
          alt: img ? img.alt : (link.dataset.title || '')
        }, -1, 1);
      });
    });

    if (prevBtn) prevBtn.addEventListener('click', () => stepLightbox(-1));
    if (nextBtn) nextBtn.addEventListener('click', () => stepLightbox(1));

    dialog.addEventListener('keydown', event => {
      if (event.key === 'ArrowLeft') {
        event.preventDefault();
        stepLightbox(-1);
      } else if (event.key === 'ArrowRight') {
        event.preventDefault();
        stepLightbox(1);
      }
    });

    dialog.addEventListener('click', event => {
      if (event.target !== dialog) return;
      const bounds = dialog.getBoundingClientRect();
      if (
        event.clientX < bounds.left ||
        event.clientX > bounds.right ||
        event.clientY < bounds.top ||
        event.clientY > bounds.bottom
      ) {
        dialog.close();
      }
    });
  }

  /* =========================================================================
     2. 影院式动态示例播放器（按需加载、点击画面播放、分组列表联动）
     ========================================================================= */
  const demos = {
    lyrics: {
      title: '逐字与双行歌词',
      category: '歌词与特效',
      description: '看唱词逐字亮起，长句自然滚动，下一句提前出现在熟悉的位置。',
      strip: true
    },
    translation: {
      title: '原文与翻译',
      category: '歌词与特效',
      description: '在有可用翻译的歌曲中，同时看见原文与中文释义。',
      strip: true
    },
    romanization: {
      title: '原文与罗马音',
      category: '歌词与特效',
      description: '切换罗马音辅助歌词，跟着读音一起唱。',
      strip: true
    },
    stardust: {
      title: '星尘跟唱',
      category: '歌词与特效',
      description: '星星沿着逐字进度移动，在唱词间留下细小的粒子拖尾。',
      strip: true
    },
    underline: {
      title: '笔触下划线',
      category: '歌词与特效',
      description: '用跟随唱词推进的笔触，标记音乐正在经过的位置。',
      strip: true
    },
    media: {
      title: '媒体控制',
      category: '交互与模式',
      description: '展开媒体卡片，查看歌曲进度，使用播放与切歌控制。',
      strip: false
    },
    search: {
      title: '手动搜索歌词',
      category: '交互与模式',
      description: '查看歌词候选与预览，切换翻译或罗马音，再应用合适的版本。',
      strip: false
    },
    positioning: {
      title: '拖动与自动避让',
      category: '交互与模式',
      description: '拖动调整位置，观察任务栏内容随可用空间变化而避让。',
      strip: true
    },
    immersive: {
      title: '沉浸模式交互',
      category: '交互与模式',
      description: '在沉浸模式中操作控制区域，离开后把空间还给任务栏。',
      strip: true
    }
  };

  const demoButtons = Array.from(document.querySelectorAll('[data-demo]'));
  const stage = document.getElementById('demoStage');
  const stageTag = document.getElementById('demoStageTag');
  const overlayPlay = document.getElementById('demoOverlayPlay');
  const video = document.getElementById('demoVideo');
  const playButton = document.getElementById('demoPlay');
  const progress = document.getElementById('demoProgress');
  const demoTime = document.getElementById('demoTime');
  const demoTitle = document.getElementById('demoTitle');
  const demoCategory = document.getElementById('demoCategory');
  const demoDescription = document.getElementById('demoDescription');
  const demoStatus = document.getElementById('demoStatus');

  if (!video || !playButton || !progress) return;

  let selectedDemo = 'lyrics';
  let demoRequest = 0;
  let showingPreviewFrame = true;
  video.muted = true;

  function formatDemoTime(seconds) {
    const value = Number.isFinite(seconds) ? Math.floor(seconds) : 0;
    return `${Math.floor(value / 60)}:${String(value % 60).padStart(2, '0')}`;
  }

  function updateDemoProgress() {
    const duration = video.duration;
    progress.disabled = !Number.isFinite(duration) || duration <= 0;
    progress.value = progress.disabled ? 0 : (video.currentTime / duration) * 100;
    progress.style.setProperty('--progress', `${progress.value}%`);
    const current = formatDemoTime(video.currentTime);
    const total = formatDemoTime(duration);
    demoTime.textContent = progress.disabled ? '0:00' : `${current} / ${total}`;
    progress.setAttribute('aria-valuetext', `${current}，共 ${total}`);
  }

  function updateDemoState() {
    const state = video.ended ? 'ended' : video.paused ? 'paused' : 'playing';
    const label = state === 'ended' ? '重新播放' : state === 'playing' ? '暂停' : '播放示例';
    playButton.dataset.state = state;
    playButton.setAttribute('aria-label', label);
    playButton.title = label;
    if (stage) stage.dataset.state = state;
    if (overlayPlay) overlayPlay.setAttribute('aria-label', state === 'playing' ? '暂停示例' : label);
  }

  async function togglePlay() {
    if (!video.paused) {
      video.pause();
      return;
    }
    const request = ++demoRequest;
    if (video.error) video.load();
    // 封面只用于预览，第一次播放仍从录屏起点开始。
    if ((showingPreviewFrame || video.ended) && video.readyState >= 1) {
      video.currentTime = 0;
    }
    showingPreviewFrame = false;
    video.muted = true;
    if (demoStatus) demoStatus.textContent = '正在加载录屏…';
    try {
      await video.play();
      if (request === demoRequest && demoStatus) demoStatus.textContent = '';
    } catch (error) {
      if (request === demoRequest && error.name !== 'AbortError' && demoStatus) {
        demoStatus.textContent = '录屏未能播放，请点击播放重试。';
      }
    }
  }

  for (const button of demoButtons) {
    button.addEventListener('click', () => {
      const key = button.dataset.demo;
      const demo = demos[key];
      if (!demo || selectedDemo === key) return;
      ++demoRequest;
      selectedDemo = key;
      video.pause();
      showingPreviewFrame = true;
      video.src = `assets/media/${key}.mp4`;
      video.load();
      if (stage) stage.dataset.strip = String(Boolean(demo.strip));
      if (stageTag) stageTag.textContent = demo.strip ? '任务栏局部录屏' : '界面交互录屏';
      video.ariaLabel = `${demo.title}功能录屏`;
      if (demoTitle) demoTitle.textContent = demo.title;
      if (demoCategory) demoCategory.textContent = demo.category;
      if (demoDescription) demoDescription.textContent = demo.description;
      if (demoStatus) demoStatus.textContent = '';
      updateDemoState();
      updateDemoProgress();
      for (const item of demoButtons) {
        item.setAttribute('aria-pressed', String(item === button));
      }
    });
  }

  playButton.addEventListener('click', togglePlay);
  if (overlayPlay) overlayPlay.addEventListener('click', togglePlay);

  video.addEventListener('play', updateDemoState);
  video.addEventListener('pause', updateDemoState);
  video.addEventListener('ended', updateDemoState);
  video.addEventListener('playing', () => { if (demoStatus) demoStatus.textContent = ''; });
  video.addEventListener('waiting', () => { if (demoStatus) demoStatus.textContent = '正在缓冲…'; });
  video.addEventListener('error', () => { if (demoStatus) demoStatus.textContent = '录屏未能加载，请点击播放重试。'; });

  function prepareDemoPreview() {
    // 轻微 seek 促使浏览器解码实际画面，避免仅加载元数据时出现黑色占位。
    if (showingPreviewFrame && video.paused && Number.isFinite(video.duration)) {
      video.currentTime = Math.min(0.1, video.duration / 2);
    }
    updateDemoProgress();
  }
  video.addEventListener('loadedmetadata', prepareDemoPreview);
  if (video.readyState >= 1) prepareDemoPreview();
  video.addEventListener('timeupdate', updateDemoProgress);

  progress.addEventListener('input', () => {
    showingPreviewFrame = false;
    if (Number.isFinite(video.duration)) {
      video.currentTime = (Number(progress.value) / 100) * video.duration;
    }
  });

  // 切换浏览器标签页或离开示例区域时停止播放，不在后台继续运行。
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) video.pause();
  });
  new IntersectionObserver(entries => {
    if (!entries[0].isIntersecting) video.pause();
  }).observe(video);

  updateDemoState();
})();
