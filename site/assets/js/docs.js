(function () {
  'use strict';

  const docsSidebar = document.getElementById('docsSidebar');
  const docsToc = document.getElementById('docsToc');
  const docsSearch = document.getElementById('docsSearch');
  const docsSearchBox = docsSearch ? docsSearch.closest('.docs-search') : null;
  const docsSearchClear = document.getElementById('docsSearchClear');
  const docsSearchMeta = document.getElementById('docsSearchMeta');
  const docsSearchStatus = document.getElementById('docsSearchStatus');
  const docsSearchNav = document.getElementById('docsSearchNav');
  const docsMatchCount = document.getElementById('docsMatchCount');
  const docsMatchPrev = document.getElementById('docsMatchPrev');
  const docsMatchNext = document.getElementById('docsMatchNext');
  const docSections = Array.from(document.querySelectorAll('.doc-section'));
  const docMainLinks = Array.from(document.querySelectorAll('#docsToc a'));
  const docAnchors = docMainLinks
    .map(link => document.getElementById(link.hash.slice(1)))
    .filter(Boolean);

  const normalizeSearchText = text => text.toLocaleLowerCase('zh-CN').replace(/\s+/g, ' ').trim();
  const escapeRegExp = str => str.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

  /* =========================================================================
     1. 自动构建二级子章节目录（按当前滚动章节自动展开，也支持箭头手动切换）
     ========================================================================= */
  const chevronSvg = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="9 6 15 12 9 18"/></svg>';
  const tocSectionMap = new Map(); // sectionId -> { link, item, row, chevron, subLinks, subHeadings }
  let manualExpandedId = '';
  let manualCollapsedId = '';

  for (const link of docMainLinks) {
    const sectionId = link.hash.slice(1);
    const section = document.getElementById(sectionId);
    if (!section) continue;

    // 只收集真正的子标题（排除章节自身标题 .doc-section-title）
    const subHeadings = Array.from(
      section.querySelectorAll(':scope > h3:not(.doc-section-title), :scope > h4')
    );

    if (!subHeadings.length || link.classList.contains('docs-toc-heading')) {
      tocSectionMap.set(sectionId, {
        link,
        item: link,
        row: null,
        chevron: null,
        subLinks: [],
        subHeadings: []
      });
      continue;
    }

    const item = document.createElement('div');
    item.className = 'docs-toc-item';
    item.dataset.tocSection = sectionId;

    const row = document.createElement('div');
    row.className = 'docs-toc-row';

    const chevron = document.createElement('button');
    chevron.type = 'button';
    chevron.className = 'docs-toc-chevron';
    chevron.setAttribute('aria-label', `展开或收起「${link.textContent.trim()}」子章节`);
    chevron.setAttribute('aria-expanded', 'false');
    chevron.innerHTML = chevronSvg;

    const subWrap = document.createElement('div');
    subWrap.className = 'docs-toc-sub';
    const subInner = document.createElement('div');
    subInner.className = 'docs-toc-sub-inner';

    const subLinks = [];
    subHeadings.forEach((heading, idx) => {
      if (!heading.id) heading.id = `${sectionId}-sub-${idx + 1}`;
      const label = heading.textContent.trim();
      const subLink = document.createElement('a');
      subLink.href = `#${heading.id}`;
      subLink.textContent = label;
      subLink.title = label;
      subInner.appendChild(subLink);
      subLinks.push(subLink);
    });

    subWrap.appendChild(subInner);
    link.replaceWith(item);
    row.appendChild(link);
    row.appendChild(chevron);
    item.appendChild(row);
    item.appendChild(subWrap);

    const entry = { link, item, row, chevron, subLinks, subHeadings };
    tocSectionMap.set(sectionId, entry);

    chevron.addEventListener('click', () => {
      const willOpen = !item.classList.contains('is-open');
      if (sectionId === activeSectionId) {
        manualCollapsedId = willOpen ? '' : sectionId;
        if (willOpen) manualExpandedId = '';
      } else {
        manualExpandedId = willOpen ? sectionId : '';
      }
      applyOpenState(activeSectionId);
    });

    for (const subLink of subLinks) {
      subLink.addEventListener('click', () => {
        manualExpandedId = '';
        manualCollapsedId = '';
        setActiveDocSection(sectionId, subLink.hash.slice(1));
        scheduleActiveDocSectionUpdate();
        closeDrawer();
      });
    }
  }

  /* =========================================================================
     2. 章节标题锚点复制按钮
     ========================================================================= */
  const linkIconSvg = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M10 13a5 5 0 0 0 7.54.54l3-3a5 5 0 0 0-7.07-7.07l-1.72 1.71"/><path d="M14 11a5 5 0 0 0-7.54-.54l-3 3a5 5 0 0 0 7.07 7.07l1.71-1.71"/></svg>';
  const checkIconSvg = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="20 6 9 17 4 12"/></svg>';

  async function copyText(text) {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      await navigator.clipboard.writeText(text);
      return;
    }
    const ta = document.createElement('textarea');
    ta.value = text;
    ta.setAttribute('readonly', '');
    ta.style.position = 'fixed';
    ta.style.opacity = '0';
    document.body.appendChild(ta);
    ta.select();
    document.execCommand('copy');
    ta.remove();
  }

  for (const section of document.querySelectorAll('.doc-section[id], .doc-group-heading[id]')) {
    const heading = section.querySelector(':scope > h2, :scope > .doc-faq-head > h2, :scope > .doc-section-title');
    if (!heading) continue;
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'doc-anchor-btn';
    btn.setAttribute('aria-label', `复制「${heading.textContent.trim()}」章节链接`);
    btn.title = '复制章节链接';
    btn.innerHTML = linkIconSvg;
    let resetTimer = 0;

    btn.addEventListener('click', async () => {
      const url = `${location.origin}${location.pathname}#${section.id}`;
      try {
        await copyText(url);
        if (history.replaceState) history.replaceState(null, '', `#${section.id}`);
        btn.classList.add('is-copied');
        btn.innerHTML = `${checkIconSvg}<span>已复制</span>`;
        window.clearTimeout(resetTimer);
        resetTimer = window.setTimeout(() => {
          btn.classList.remove('is-copied');
          btn.innerHTML = linkIconSvg;
        }, 1600);
      } catch {
        location.hash = section.id;
      }
    });

    heading.appendChild(btn);
  }

  /* =========================================================================
     3. 常见问题排查全部展开 / 收起
     ========================================================================= */
  const faqToggleAll = document.getElementById('faqToggleAll');
  const faqItems = Array.from(document.querySelectorAll('#faqList .doc-faq'));

  function syncFaqToggleLabel() {
    if (!faqToggleAll || !faqItems.length) return;
    const allOpen = faqItems.every(item => item.open);
    faqToggleAll.textContent = allOpen ? '全部收起' : '全部展开';
    faqToggleAll.setAttribute('aria-expanded', String(allOpen));
  }

  if (faqToggleAll && faqItems.length) {
    faqToggleAll.addEventListener('click', () => {
      const nextOpen = !faqItems.every(item => item.open);
      for (const item of faqItems) item.open = nextOpen;
      syncFaqToggleLabel();
    });
    for (const item of faqItems) {
      item.addEventListener('toggle', syncFaqToggleLabel);
    }
  }

  /* =========================================================================
     4. 多关键词文档搜索、行级突出与命中跳转
     ========================================================================= */
  let allMarks = [];
  let currentMarkIndex = -1;
  let hasNavigatedMatch = false;

  function highlightSearchMatches(section, terms) {
    for (const mark of section.querySelectorAll('mark.doc-search-match')) {
      mark.replaceWith(document.createTextNode(mark.textContent));
    }
    section.normalize();
    if (!terms.length) return [];

    const walker = document.createTreeWalker(section, NodeFilter.SHOW_TEXT, {
      acceptNode(node) {
        const parent = node.parentElement;
        if (!parent || parent.closest('.doc-anchor-btn, .doc-faq-toggle')) {
          return NodeFilter.FILTER_REJECT;
        }
        return NodeFilter.FILTER_ACCEPT;
      }
    });

    const nodes = [];
    let content = '';
    while (walker.nextNode()) {
      const node = walker.currentNode;
      nodes.push({ node, start: content.length });
      content += node.textContent;
    }

    const pattern = terms.map(escapeRegExp).join('|');
    const ranges = Array.from(content.matchAll(new RegExp(pattern, 'gi')), match => ({
      start: match.index,
      end: match.index + match[0].length
    }));
    if (!ranges.length) return [];

    const createdMarks = [];
    for (const { node, start } of nodes) {
      const text = node.textContent;
      const matches = ranges.filter(range => range.start < start + text.length && range.end > start);
      if (!matches.length) continue;
      const fragment = document.createDocumentFragment();
      let offset = 0;
      for (const match of matches) {
        const begin = Math.max(0, match.start - start);
        const end = Math.min(text.length, match.end - start);
        if (begin < offset) continue;
        fragment.append(document.createTextNode(text.slice(offset, begin)));
        const mark = document.createElement('mark');
        mark.className = 'doc-search-match';
        mark.textContent = text.slice(begin, end);
        fragment.append(mark);
        createdMarks.push(mark);
        offset = end;
      }
      fragment.append(document.createTextNode(text.slice(offset)));
      node.replaceWith(fragment);
    }
    return createdMarks;
  }

  function updateSectionSearchFocus(section, hasQuery) {
    for (const dl of section.querySelectorAll('.doc-settings')) {
      const rows = Array.from(dl.children);
      const hitRows = hasQuery ? rows.filter(row => row.querySelector('mark.doc-search-match')) : [];
      for (const row of rows) {
        const isHit = hitRows.includes(row);
        row.classList.toggle('is-search-hit', hasQuery && isHit);
        row.classList.toggle('is-search-dim', hasQuery && hitRows.length > 0 && !isHit);
      }
    }

    const faqs = Array.from(section.querySelectorAll('.doc-faq'));
    if (faqs.length) {
      const hitFaqs = hasQuery ? faqs.filter(faq => faq.querySelector('mark.doc-search-match')) : [];
      for (const faq of faqs) {
        const isHit = hitFaqs.includes(faq);
        if (hasQuery && isHit) faq.open = true;
        faq.classList.toggle('is-search-dim', hasQuery && hitFaqs.length > 0 && !isHit);
      }
      syncFaqToggleLabel();
    }
  }

  function focusMatch(index, shouldScroll = true) {
    if (!allMarks.length) {
      currentMarkIndex = -1;
      if (docsMatchCount) docsMatchCount.textContent = '';
      return;
    }
    if (currentMarkIndex >= 0 && allMarks[currentMarkIndex]) {
      allMarks[currentMarkIndex].classList.remove('is-current');
    }
    currentMarkIndex = (index + allMarks.length) % allMarks.length;
    const mark = allMarks[currentMarkIndex];
    mark.classList.add('is-current');
    const faq = mark.closest('.doc-faq');
    if (faq && !faq.open) {
      faq.open = true;
      syncFaqToggleLabel();
    }
    if (docsMatchCount) {
      docsMatchCount.textContent = `${currentMarkIndex + 1}/${allMarks.length}`;
    }
    if (shouldScroll) {
      const smooth = !matchMedia('(prefers-reduced-motion: reduce)').matches;
      mark.scrollIntoView({ behavior: smooth ? 'smooth' : 'auto', block: 'center' });
    }
  }

  function runSearch() {
    if (!docsSearch) return;
    const raw = normalizeSearchText(docsSearch.value);
    const terms = raw ? Array.from(new Set(raw.split(' ').filter(Boolean))) : [];
    const hasQuery = terms.length > 0;

    if (docsSearchBox) docsSearchBox.classList.toggle('has-value', hasQuery);
    if (docsSearchClear) docsSearchClear.hidden = !hasQuery;

    let matchedSections = 0;
    allMarks = [];
    currentMarkIndex = -1;
    hasNavigatedMatch = false;

    for (const section of docSections) {
      const text = normalizeSearchText(section.textContent);
      const visible = !hasQuery || terms.every(term => text.includes(term));
      section.hidden = !visible;
      const marks = highlightSearchMatches(section, visible ? terms : []);
      if (visible && marks.length) allMarks.push(...marks);
      updateSectionSearchFocus(section, visible && hasQuery);
      const entry = tocSectionMap.get(section.id);
      if (entry) entry.item.hidden = !visible;
      if (visible) matchedSections += 1;
    }

    for (const group of document.querySelectorAll('[data-doc-group]')) {
      const heading = group.querySelector('.docs-toc-heading');
      const headingSection = heading ? document.getElementById(heading.hash.slice(1)) : null;
      const listItems = Array.from(group.querySelectorAll('.docs-toc-list > *'));
      const hasVisibleChild = listItems.some(el => !el.hidden);
      group.hidden = hasQuery && !hasVisibleChild;
      if (headingSection) headingSection.hidden = hasQuery && !hasVisibleChild;
    }

    if (docsSearchMeta) docsSearchMeta.hidden = !hasQuery;
    if (docsSearchStatus) {
      docsSearchStatus.textContent = hasQuery
        ? (matchedSections ? `命中 ${matchedSections} 章` : '未找到相关内容')
        : '';
    }
    if (docsSearchNav) docsSearchNav.hidden = !hasQuery || allMarks.length === 0;
    if (allMarks.length && docsMatchCount) {
      docsMatchCount.textContent = `${allMarks.length} 处`;
    }

    scheduleActiveDocSectionUpdate(true);
  }

  function stepSearchMatch(delta) {
    if (!allMarks.length) return;
    if (!hasNavigatedMatch) {
      hasNavigatedMatch = true;
      focusMatch(delta > 0 ? 0 : allMarks.length - 1, true);
    } else {
      focusMatch(currentMarkIndex + delta, true);
    }
  }

  if (docsSearch) {
    docsSearch.addEventListener('input', runSearch);
    docsSearch.addEventListener('keydown', event => {
      if (event.key === 'Enter' && allMarks.length) {
        event.preventDefault();
        stepSearchMatch(event.shiftKey ? -1 : 1);
        if (window.innerWidth <= 820) closeDrawer();
      } else if (event.key === 'Escape') {
        if (docsSearch.value) {
          docsSearch.value = '';
          runSearch();
        } else {
          docsSearch.blur();
        }
      }
    });
  }

  if (docsSearchClear && docsSearch) {
    docsSearchClear.addEventListener('click', () => {
      docsSearch.value = '';
      runSearch();
      docsSearch.focus();
    });
  }
  if (docsMatchPrev) docsMatchPrev.addEventListener('click', () => stepSearchMatch(-1));
  if (docsMatchNext) docsMatchNext.addEventListener('click', () => stepSearchMatch(1));

  // 全局按 "/" 快速聚焦文档搜索
  document.addEventListener('keydown', event => {
    if (event.key !== '/' || event.ctrlKey || event.metaKey || event.altKey) return;
    const tag = document.activeElement?.tagName;
    if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || document.activeElement?.isContentEditable) return;
    if (!docsSearch) return;
    event.preventDefault();
    if (window.innerWidth <= 820) openDrawer();
    docsSearch.focus();
    docsSearch.select();
  });

  /* =========================================================================
     5. 目录滚动高亮、自动展开当前章节子标题与容器内柔和跟随
     ========================================================================= */
  let sidebarHovered = false;
  let activeSectionId = '';
  let activeSubId = '';

  if (docsSidebar) {
    docsSidebar.addEventListener('pointerenter', () => { sidebarHovered = true; });
    docsSidebar.addEventListener('pointerleave', () => { sidebarHovered = false; });
  }

  function applyOpenState(currentId) {
    for (const [id, entry] of tocSectionMap.entries()) {
      if (!entry.subLinks.length) continue;
      const shouldOpen = (id === currentId && id !== manualCollapsedId) || id === manualExpandedId;
      entry.item.classList.toggle('is-open', shouldOpen);
      if (entry.chevron) entry.chevron.setAttribute('aria-expanded', String(shouldOpen));
    }
  }

  let tocFollowTimer = 0;
  function keepTocItemVisible(targetEl) {
    if (!targetEl || !docsToc || sidebarHovered || window.innerWidth <= 820) return;
    const tocRect = docsToc.getBoundingClientRect();
    const elRect = targetEl.getBoundingClientRect();
    const pad = 28;
    if (elRect.top < tocRect.top + pad) {
      docsToc.scrollTop += elRect.top - tocRect.top - pad;
    } else if (elRect.bottom > tocRect.bottom - pad) {
      docsToc.scrollTop += elRect.bottom - tocRect.bottom + pad;
    }
  }

  function setActiveDocSection(sectionId, subId = '') {
    const sectionChanged = sectionId !== activeSectionId;
    if (sectionChanged) {
      manualExpandedId = '';
      manualCollapsedId = '';
    }
    activeSectionId = sectionId;
    activeSubId = subId;

    let focusEl = null;

    for (const [id, entry] of tocSectionMap.entries()) {
      const isSectionActive = id === sectionId;
      entry.link.classList.toggle('active', isSectionActive);
      if (entry.row) entry.row.classList.toggle('active', isSectionActive);
      if (isSectionActive) focusEl = entry.row || entry.link;

      for (const subLink of entry.subLinks) {
        const isSubActive = isSectionActive && subLink.hash === `#${subId}`;
        subLink.classList.toggle('active', isSubActive);
        if (isSubActive) focusEl = subLink;
      }
    }

    applyOpenState(sectionId);
    keepTocItemVisible(focusEl);
    if (sectionChanged && focusEl) {
      window.clearTimeout(tocFollowTimer);
      tocFollowTimer = window.setTimeout(() => keepTocItemVisible(focusEl), 240);
    }
  }

  let activeDocUpdateTimer = 0;

  function updateActiveDocSection() {
    const marker = 148;
    const pageBottom = window.scrollY + window.innerHeight >= document.documentElement.scrollHeight - 2;
    let nextSectionId = '';

    for (const anchor of docAnchors) {
      if (anchor.hidden) continue;
      if (anchor.getBoundingClientRect().top <= marker) nextSectionId = anchor.id;
      else break;
    }

    if (pageBottom) {
      const lastVisible = docAnchors.findLast(anchor => !anchor.hidden);
      if (lastVisible) nextSectionId = lastVisible.id;
    }

    if (!nextSectionId) return;

    let nextSubId = '';
    const entry = tocSectionMap.get(nextSectionId);
    if (entry && entry.subHeadings.length) {
      for (const heading of entry.subHeadings) {
        if (heading.getBoundingClientRect().top <= marker) nextSubId = heading.id;
        else break;
      }
      if (pageBottom && nextSectionId === docAnchors.findLast(a => !a.hidden)?.id) {
        nextSubId = entry.subHeadings[entry.subHeadings.length - 1].id;
      }
    }

    setActiveDocSection(nextSectionId, nextSubId);
  }

  function scheduleActiveDocSectionUpdate(immediate = false) {
    window.clearTimeout(activeDocUpdateTimer);
    activeDocUpdateTimer = window.setTimeout(updateActiveDocSection, immediate ? 0 : 80);
  }

  window.addEventListener('scroll', () => scheduleActiveDocSectionUpdate(), { passive: true });

  /* =========================================================================
     6. 移动端悬浮目录抽屉
     ========================================================================= */
  const drawerFab = document.getElementById('docsDrawerFab');
  const drawerBackdrop = document.getElementById('docsDrawerBackdrop');
  const drawerClose = document.getElementById('docsDrawerClose');

  function openDrawer() {
    if (!docsSidebar) return;
    docsSidebar.classList.add('open');
    if (drawerBackdrop) drawerBackdrop.classList.add('open');
    if (drawerFab) drawerFab.setAttribute('aria-expanded', 'true');
  }

  function closeDrawer() {
    if (!docsSidebar) return;
    docsSidebar.classList.remove('open');
    if (drawerBackdrop) drawerBackdrop.classList.remove('open');
    if (drawerFab) drawerFab.setAttribute('aria-expanded', 'false');
  }

  if (drawerFab) {
    drawerFab.addEventListener('click', () => {
      if (docsSidebar?.classList.contains('open')) closeDrawer();
      else openDrawer();
    });
  }
  if (drawerBackdrop) drawerBackdrop.addEventListener('click', closeDrawer);
  if (drawerClose) drawerClose.addEventListener('click', closeDrawer);
  document.addEventListener('keydown', event => {
    if (event.key === 'Escape' && docsSidebar?.classList.contains('open')) closeDrawer();
  });

  for (const link of docMainLinks) {
    link.addEventListener('click', () => {
      manualExpandedId = '';
      manualCollapsedId = '';
      setActiveDocSection(link.hash.slice(1), '');
      scheduleActiveDocSectionUpdate();
      closeDrawer();
    });
  }

  updateActiveDocSection();

  /* =========================================================================
     7. 文档配图灯箱
     ========================================================================= */
  const docImageDialog = document.getElementById('docImageDialog');
  const docImageDialogImg = document.getElementById('docImageDialogImg');
  const docImageDialogTitle = document.getElementById('docImageDialogTitle');

  if (docImageDialog && docImageDialogImg) {
    for (const zoom of document.querySelectorAll('.doc-figure-zoom')) {
      zoom.addEventListener('click', () => {
        const image = zoom.querySelector('img');
        if (!image) return;
        const caption = zoom.closest('.doc-figure')?.querySelector('figcaption')?.textContent?.trim();
        docImageDialogImg.src = image.currentSrc || image.src;
        docImageDialogImg.alt = image.alt;
        if (docImageDialogTitle) docImageDialogTitle.textContent = caption || image.alt || '图片预览';
        docImageDialog.showModal();
      });
    }
    docImageDialog.addEventListener('click', event => {
      if (event.target === docImageDialog || event.target === docImageDialogImg) {
        docImageDialog.close();
      }
    });
  }
})();
