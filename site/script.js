(() => {
  const REPO = 'agney628-teb/usb-cam-studio';
  const FALLBACK = {
    tag: 'v1.0.0',
    windows: {
      name: 'UsbCamStudio-Setup-1.0.0.exe',
      url: `https://github.com/${REPO}/releases/download/v1.0.0/UsbCamStudio-Setup-1.0.0.exe`,
      size: 55545120
    },
    apk: {
      name: 'UsbCamStudio.apk',
      url: `https://github.com/${REPO}/releases/download/v1.0.0/UsbCamStudio.apk`,
      size: 874306
    }
  };

  const BRAND_GUIDES = {
    samsung: [
      'Open <strong>Settings &rarr; About phone &rarr; Software information</strong>.',
      'Tap <strong>Build number</strong> 7 times until Developer mode turns on.',
      'Go back to <strong>Settings &rarr; Developer options</strong> and turn on <strong>USB debugging</strong>.'
    ],
    xiaomi: [
      'Open <strong>Settings &rarr; About phone</strong> and tap <strong>MIUI / HyperOS version</strong> 7 times.',
      'Go to <strong>Settings &rarr; Additional settings &rarr; Developer options</strong>.',
      'Turn on <strong>USB debugging</strong> (and <strong>Install via USB</strong> if installing the APK from Windows).'
    ],
    oneplus: [
      'Open <strong>Settings &rarr; About device &rarr; Version</strong>.',
      'Tap <strong>Build number</strong> 7 times to enable Developer mode.',
      'Go to <strong>Settings &rarr; System / Additional settings &rarr; Developer options</strong> and enable <strong>USB debugging</strong>.'
    ],
    other: [
      'Open <strong>Settings &rarr; About phone</strong> and tap <strong>Build number</strong> 7 times.',
      'Open <strong>System &rarr; Developer options</strong>.',
      'Turn on <strong>USB debugging</strong>, then plug in your USB cable.'
    ]
  };

  const fmtMB = (bytes) => `${(bytes / (1024 * 1024)).toFixed(bytes >= 10 * 1024 * 1024 ? 1 : 2)} MB`;
  const reduced = window.matchMedia('(prefers-reduced-motion: reduce)').matches;

  // Header border on scroll + restrained GPU parallax
  const header = document.getElementById('header');
  const parallaxEls = Array.from(document.querySelectorAll('[data-parallax]'));
  let queued = false;

  const updateScroll = () => {
    const y = window.scrollY;
    header?.classList.toggle('scrolled', y > 16);
    if (!reduced) {
      for (const el of parallaxEls) {
        const factor = parseFloat(el.getAttribute('data-parallax') || '0');
        const shift = (y * factor).toFixed(1);
        if (el.classList.contains('ambient-wash')) {
          el.style.transform = `translate3d(-50%, ${shift}px, 0)`;
        } else {
          el.style.transform = `translate3d(0, ${shift}px, 0)`;
        }
      }
    }
    queued = false;
  };

  window.addEventListener('scroll', () => {
    if (!queued) {
      queued = true;
      requestAnimationFrame(updateScroll);
    }
  }, { passive: true });
  updateScroll();

  // Gentle scroll reveal
  const io = new IntersectionObserver((entries) => {
    for (const entry of entries) {
      if (!entry.isIntersecting) continue;
      entry.target.classList.add('in');
      io.unobserve(entry.target);
    }
  }, { threshold: 0.12 });
  document.querySelectorAll('.reveal').forEach((el) => io.observe(el));

  // Android brand setup tabs
  const panel = document.getElementById('brandPanel');
  const tabs = document.querySelectorAll('.brand-tabs .tab');
  tabs.forEach((btn) => {
    btn.addEventListener('click', () => {
      const key = btn.getAttribute('data-brand');
      const steps = BRAND_GUIDES[key];
      if (!steps || !panel) return;
      tabs.forEach((t) => {
        t.classList.toggle('active', t === btn);
        t.setAttribute('aria-selected', t === btn ? 'true' : 'false');
      });
      panel.innerHTML = `<ol class="mini-steps">${steps.map((s) => `<li>${s}</li>`).join('')}</ol>`;
    });
  });

  // Copy SHA-256 checksum
  const copyBtn = document.getElementById('copySha');
  copyBtn?.addEventListener('click', async () => {
    const sha = copyBtn.getAttribute('data-sha') || '';
    try {
      await navigator.clipboard.writeText(sha);
      copyBtn.textContent = 'Copied';
      setTimeout(() => { copyBtn.textContent = 'Copy hash'; }, 1600);
    } catch {
      copyBtn.textContent = 'Copy failed';
    }
  });

  // Hydrate latest release directly from GitHub Releases (falls back to verified v1.0.0)
  const applyRelease = (tag, win, apk) => {
    const relTag = document.getElementById('relTag');
    const heroVer = document.getElementById('heroVersion');
    if (relTag) relTag.textContent = tag;
    if (heroVer) heroVer.textContent = tag;

    if (win) {
      document.querySelectorAll('[data-dl="windows"]').forEach((a) => (a.href = win.url));
      document.querySelectorAll('[data-meta="windows"]').forEach((m) => (m.textContent = fmtMB(win.size)));
      const wn = document.getElementById('winName');
      const si = document.getElementById('stepInstaller');
      if (wn) wn.textContent = win.name;
      if (si) si.textContent = win.name;
    }
    if (apk) {
      document.querySelectorAll('[data-dl="apk"]').forEach((a) => (a.href = apk.url));
      document.querySelectorAll('[data-meta="apk"]').forEach((m) => (m.textContent = fmtMB(apk.size)));
      const an = document.getElementById('apkName');
      if (an) an.textContent = apk.name;
    }
  };

  fetch(`https://api.github.com/repos/${REPO}/releases/latest`, {
    headers: { Accept: 'application/vnd.github+json' }
  })
    .then((r) => (r.ok ? r.json() : Promise.reject(r.status)))
    .then((data) => {
      const assets = Array.isArray(data.assets) ? data.assets : [];
      const exe = assets.find((a) => /\.exe$/i.test(a.name));
      const apk = assets.find((a) => /\.apk$/i.test(a.name));
      applyRelease(
        data.tag_name || FALLBACK.tag,
        exe ? { name: exe.name, url: exe.browser_download_url, size: exe.size } : FALLBACK.windows,
        apk ? { name: apk.name, url: apk.browser_download_url, size: apk.size } : FALLBACK.apk
      );
    })
    .catch(() => applyRelease(FALLBACK.tag, FALLBACK.windows, FALLBACK.apk));
})();
