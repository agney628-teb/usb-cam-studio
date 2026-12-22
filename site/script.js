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

  const fmtMB = (bytes) => `${(bytes / (1024 * 1024)).toFixed(bytes >= 10 * 1024 * 1024 ? 1 : 2)} MB`;
  const reduceMotion = window.matchMedia('(prefers-reduced-motion: reduce)').matches;

  // Navbar scrolled state
  const navbar = document.getElementById('navbar');
  const onScrollNav = () => navbar?.classList.toggle('scrolled', window.scrollY > 24);
  onScrollNav();

  // GPU-accelerated scroll parallax
  const parallaxEls = Array.from(document.querySelectorAll('[data-parallax]'));
  let ticking = false;
  const applyParallax = () => {
    const y = window.scrollY;
    for (const el of parallaxEls) {
      const speed = parseFloat(el.getAttribute('data-parallax') || '0');
      el.style.transform = `translate3d(0, ${(y * speed).toFixed(1)}px, 0)`;
    }
    onScrollNav();
    ticking = false;
  };
  if (!reduceMotion && parallaxEls.length) {
    window.addEventListener('scroll', () => {
      if (!ticking) {
        ticking = true;
        requestAnimationFrame(applyParallax);
      }
    }, { passive: true });
  } else {
    window.addEventListener('scroll', onScrollNav, { passive: true });
  }

  // 3D mouse-tilt on hero Studio mockup
  const tiltCard = document.getElementById('tiltCard');
  if (tiltCard && !reduceMotion && window.matchMedia('(pointer: fine)').matches) {
    const visual = tiltCard.closest('.hero-visual');
    visual?.addEventListener('mousemove', (e) => {
      const r = visual.getBoundingClientRect();
      const px = (e.clientX - r.left) / r.width - 0.5;
      const py = (e.clientY - r.top) / r.height - 0.5;
      tiltCard.style.transform = `rotateY(${(px * 10).toFixed(2)}deg) rotateX(${(-py * 8).toFixed(2)}deg)`;
    });
    visual?.addEventListener('mouseleave', () => {
      tiltCard.style.transform = 'rotateY(0deg) rotateX(0deg)';
    });
  }

  // Cursor spotlight on glass feature cards
  document.querySelectorAll('.spotlight').forEach((card) => {
    card.addEventListener('mousemove', (e) => {
      const r = card.getBoundingClientRect();
      card.style.setProperty('--mx', `${e.clientX - r.left}px`);
      card.style.setProperty('--my', `${e.clientY - r.top}px`);
    });
  });

  // Scroll-reveal + benchmark bar animations
  const revealObserver = new IntersectionObserver((entries) => {
    for (const entry of entries) {
      if (!entry.isIntersecting) continue;
      entry.target.classList.add('visible');
      entry.target.querySelectorAll('.bar-fill[data-width]').forEach((bar) => {
        bar.style.width = bar.getAttribute('data-width');
      });
      revealObserver.unobserve(entry.target);
    }
  }, { threshold: 0.14 });

  document.querySelectorAll('.reveal').forEach((el) => revealObserver.observe(el));

  // Copy SHA-256 checksum
  const copyBtn = document.getElementById('copySha');
  copyBtn?.addEventListener('click', async () => {
    const sha = copyBtn.getAttribute('data-sha') || '';
    try {
      await navigator.clipboard.writeText(sha);
      const orig = copyBtn.textContent;
      copyBtn.textContent = 'Copied!';
      setTimeout(() => { copyBtn.textContent = orig; }, 1600);
    } catch {
      copyBtn.textContent = 'Copy failed';
    }
  });

  // Live GitHub Releases API hydration (always falls back cleanly to verified v1.0.0 URLs)
  const applyRelease = (tag, winAsset, apkAsset) => {
    const relTag = document.getElementById('relTag');
    if (relTag) relTag.textContent = tag;

    if (winAsset) {
      document.querySelectorAll('[data-dl="windows"]').forEach((a) => (a.href = winAsset.url));
      document.querySelectorAll('[data-meta="windows"]').forEach((m) => (m.textContent = fmtMB(winAsset.size)));
      const wf = document.getElementById('winFile');
      if (wf) wf.textContent = winAsset.name;
    }
    if (apkAsset) {
      document.querySelectorAll('[data-dl="apk"]').forEach((a) => (a.href = apkAsset.url));
      document.querySelectorAll('[data-meta="apk"]').forEach((m) => (m.textContent = fmtMB(apkAsset.size)));
      const af = document.getElementById('apkFile');
      if (af) af.textContent = apkAsset.name;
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
    .catch(() => {
      applyRelease(FALLBACK.tag, FALLBACK.windows, FALLBACK.apk);
    });
})();
