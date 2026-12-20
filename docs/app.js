/* ==========================================================================
   Picasa 4 (ever) — Interactive App Showcase Controller
   ========================================================================== */

(function () {
  const FOLDERS = [
    { id: 'all', name: 'All Photos & Videos', year: '2026', count: 12, dates: '14 Mar 2024 – 18 Nov 2026' },
    { id: 'kyoto', name: 'Kyoto Autumn Trip', year: '2026', count: 148, dates: '12 Nov – 18 Nov 2026' },
    { id: 'highlands', name: 'Scottish Highlands', year: '2026', count: 214, dates: '04 Oct – 09 Oct 2026' },
    { id: 'coastal', name: 'Portugal Coastal Drive', year: '2026', count: 312, dates: '19 Jul – 28 Jul 2026' },
    { id: 'alps', name: 'Swiss Alps Hiking', year: '2025', count: 289, dates: '08 Sep – 15 Sep 2025' },
    { id: 'tokyo', name: 'Tokyo Street & Food', year: '2025', count: 95, dates: '21 May – 27 May 2025' },
    { id: 'weekend', name: 'Weekend Coffee & Film', year: '2025', count: 64, dates: '02 Feb – 14 Apr 2025' },
    { id: 'london', name: 'London River Walks', year: '2024', count: 176, dates: '11 Oct – 22 Oct 2024' },
    { id: 'sailing', name: 'Mediterranean Sailing', year: '2024', count: 128, dates: '15 Jun – 23 Jun 2024' },
  ];

  const MEDIA = [
    {
      id: 'm1', folder: 'kyoto', title: 'DSC_4821.heic', src: 'assets/kyoto.jpg',
      gps: true, video: false, starred: true,
      camera: 'Sony A7 IV', lens: '35mm f/1.8', iso: 'ISO 200', shutter: '1/320s',
      coords: '35.0116° N, 135.7681° E', place: 'Higashiyama, Kyoto', size: '4.8 MB',
      path: 'D:/Photos/2026/Kyoto_Autumn/DSC_4821.heic'
    },
    {
      id: 'm2', folder: 'highlands', title: 'IMG_7204.jpg', src: 'assets/highlands.jpg',
      gps: true, video: false, starred: true,
      camera: 'Fujifilm X-T5', lens: '23mm f/2.0', iso: 'ISO 125', shutter: '1/500s',
      coords: '56.6826° N, 5.1023° W', place: 'Glencoe, Scotland', size: '6.2 MB',
      path: 'D:/Photos/2026/Scottish_Highlands/IMG_7204.jpg'
    },
    {
      id: 'm3', folder: 'coastal', title: 'VID_20260722.mp4', src: 'assets/coastal.jpg',
      gps: true, video: true, starred: false,
      camera: 'iPhone 16 Pro', lens: '24mm f/1.8', iso: 'ISO 64', shutter: '4K 60fps',
      coords: '37.0891° N, 8.2479° W', place: 'Algarve, Portugal', size: '84.3 MB',
      path: 'D:/Photos/2026/Portugal_Coastal/VID_20260722.mp4'
    },
    {
      id: 'm4', folder: 'alps', title: 'P1040912.jpg', src: 'assets/alps.jpg',
      gps: true, video: false, starred: true,
      camera: 'Nikon Z6 III', lens: '28mm f/2.8', iso: 'ISO 100', shutter: '1/800s',
      coords: '46.5472° N, 7.9821° E', place: 'Lauterbrunnen, CH', size: '7.1 MB',
      path: 'D:/Photos/2025/Swiss_Alps/P1040912.jpg'
    },
    {
      id: 'm5', folder: 'tokyo', title: 'VID_SHINJUKU_09.mov', src: 'assets/tokyo.jpg',
      gps: true, video: true, starred: true,
      camera: 'Sony A7 IV', lens: '35mm f/1.4', iso: 'ISO 1600', shutter: '4K 30fps',
      coords: '35.6938° N, 139.7034° E', place: 'Omoide Yokocho, Tokyo', size: '112.0 MB',
      path: 'D:/Photos/2025/Tokyo_Street/VID_SHINJUKU_09.mov'
    },
    {
      id: 'm6', folder: 'weekend', title: 'IMG_3019.heic', src: 'assets/coffee.jpg',
      gps: false, video: false, starred: false,
      camera: 'Ricoh GR IIIx', lens: '40mm f/2.8', iso: 'ISO 400', shutter: '1/160s',
      coords: 'No GPS tag', place: 'Local Cafe', size: '3.1 MB',
      path: 'D:/Photos/2025/Weekend_Coffee/IMG_3019.heic'
    },
    {
      id: 'm7', folder: 'weekend', title: 'BARNEY_PARK.jpg', src: 'assets/dog.jpg',
      gps: true, video: false, starred: true,
      camera: 'Canon R6 II', lens: '50mm f/1.8', iso: 'ISO 160', shutter: '1/1000s',
      coords: '51.5074° N, 0.1657° W', place: 'Hyde Park, London', size: '5.4 MB',
      path: 'D:/Photos/2025/Weekend_Coffee/BARNEY_PARK.jpg'
    },
    {
      id: 'm8', folder: 'london', title: 'THAMES_DUSK.jpg', src: 'assets/london.jpg',
      gps: true, video: false, starred: false,
      camera: 'Fujifilm X-T5', lens: '35mm f/2.0', iso: 'ISO 320', shutter: '1/125s',
      coords: '51.5081° N, 0.1195° W', place: 'Waterloo Bridge, UK', size: '5.9 MB',
      path: 'D:/Photos/2024/London_Walks/THAMES_DUSK.jpg'
    },
    {
      id: 'm9', folder: 'sailing', title: 'SAIL_CLIP_04.mp4', src: 'assets/sailing.jpg',
      gps: true, video: true, starred: false,
      camera: 'GoPro Hero 13', lens: '16mm f/2.5', iso: 'ISO 100', shutter: '4K 60fps',
      coords: '39.5696° N, 2.6502° E', place: 'Mallorca, Spain', size: '68.4 MB',
      path: 'D:/Photos/2024/Med_Sailing/SAIL_CLIP_04.mp4'
    },
    {
      id: 'm10', folder: 'highlands', title: 'PINE_TRAIL.jpg', src: 'assets/forest.jpg',
      gps: true, video: false, starred: true,
      camera: 'Sony A7 IV', lens: '24mm f/2.8', iso: 'ISO 250', shutter: '1/250s',
      coords: '57.1497° N, 3.8290° W', place: 'Cairngorms, Scotland', size: '6.8 MB',
      path: 'D:/Photos/2026/Scottish_Highlands/PINE_TRAIL.jpg'
    },
    {
      id: 'm11', folder: 'weekend', title: 'FILM_DESK.jpg', src: 'assets/camera.jpg',
      gps: false, video: false, starred: false,
      camera: 'Ricoh GR IIIx', lens: '40mm f/2.8', iso: 'ISO 200', shutter: '1/80s',
      coords: 'No GPS tag', place: 'Home Studio', size: '3.9 MB',
      path: 'D:/Photos/2025/Weekend_Coffee/FILM_DESK.jpg'
    },
    {
      id: 'm12', folder: 'alps', title: 'MILKYWAY_CAMP.heic', src: 'assets/camp.jpg',
      gps: true, video: false, starred: true,
      camera: 'Nikon Z6 III', lens: '20mm f/1.8', iso: 'ISO 3200', shutter: '15s',
      coords: '46.0207° N, 7.7491° E', place: 'Zermatt Ridge, CH', size: '8.4 MB',
      path: 'D:/Photos/2025/Swiss_Alps/MILKYWAY_CAMP.heic'
    }
  ];

  // State
  const state = {
    view: 'gallery', // 'gallery' | 'viewer' | 'inspector'
    folderId: 'all',
    selectedId: 'm1',
    filters: { video: false, starred: false, gps: false },
    search: '',
    tray: [],
    zoom: 4,
    fixes: { brightness: 100, contrast: 100, warmth: 0, bw: false }
  };

  // DOM References
  const sidebarEl = document.getElementById('demo-sidebar');
  const mainEl = document.getElementById('demo-main');
  const statusLeftEl = document.getElementById('demo-status-left');
  const trayPlaceholderEl = document.getElementById('demo-tray-placeholder');
  const trayThumbsEl = document.getElementById('demo-tray-thumbs');
  const btnEmailTray = document.getElementById('btn-email-tray');
  const btnAlbumTray = document.getElementById('btn-album-tray');
  const btnClearTray = document.getElementById('btn-clear-tray');
  const searchInput = document.getElementById('demo-search');
  const zoomInput = document.getElementById('demo-zoom');

  function getFilteredMedia() {
    return MEDIA.filter((item) => {
      if (state.folderId !== 'all' && item.folder !== state.folderId) return false;
      if (state.filters.video && !item.video) return false;
      if (state.filters.starred && !item.starred) return false;
      if (state.filters.gps && !item.gps) return false;
      if (state.search.trim()) {
        const q = state.search.trim().toLowerCase();
        const folderObj = FOLDERS.find((f) => f.id === item.folder);
        const matchFile = item.title.toLowerCase().includes(q) || item.place.toLowerCase().includes(q);
        const matchFolder = folderObj && folderObj.name.toLowerCase().includes(q);
        if (!matchFile && !matchFolder) return false;
      }
      return true;
    });
  }

  function renderSidebar() {
    let html = '';
    let currentYear = '';
    FOLDERS.forEach((f) => {
      if (f.year !== currentYear) {
        currentYear = f.year;
        html += `<div class="year-pill">${currentYear}</div>`;
      }
      const active = f.id === state.folderId ? 'active' : '';
      html += `
        <div class="folder-item ${active}" data-folder="${f.id}" role="button" tabindex="0">
          <div class="folder-left">
            <span aria-hidden="true">📁</span>
            <span class="folder-name">${f.name}</span>
          </div>
          <span class="folder-count">(${f.count})</span>
        </div>
      `;
    });
    sidebarEl.innerHTML = html;

    sidebarEl.querySelectorAll('.folder-item').forEach((el) => {
      el.addEventListener('click', () => {
        state.folderId = el.dataset.folder;
        if (state.view !== 'gallery') {
          setView('gallery');
        } else {
          renderAll();
        }
      });
    });
  }

  function renderTray() {
    const hasItems = state.tray.length > 0;
    trayPlaceholderEl.style.display = hasItems ? 'none' : 'inline';
    btnEmailTray.disabled = !hasItems;
    btnAlbumTray.disabled = !hasItems;
    btnClearTray.disabled = !hasItems;

    trayThumbsEl.innerHTML = state.tray
      .map((id) => {
        const item = MEDIA.find((m) => m.id === id);
        return item ? `<img src="${item.src}" alt="${item.title}" class="tray-mini" title="${item.title}" />` : '';
      })
      .join('');
  }

  function renderGallery() {
    const folder = FOLDERS.find((f) => f.id === state.folderId) || FOLDERS[0];
    const items = getFilteredMedia();

    let gridHtml = '';
    if (items.length === 0) {
      gridHtml = `<p style="color:#64748b;font-size:13px;padding:24px 0;">No items match the current filter.</p>`;
    } else {
      gridHtml = `<div class="thumb-grid" style="--grid-cols: ${state.zoom};">` +
        items.map((item) => {
          const isSelected = item.id === state.selectedId ? 'selected' : '';
          const inTray = state.tray.includes(item.id) ? 'in-tray' : '';
          return `
            <div class="thumb-card ${isSelected} ${inTray}" data-id="${item.id}">
              <img src="${item.src}" alt="${item.title}" loading="lazy" />
              ${item.starred ? '<span class="thumb-star" title="Starred">★</span>' : ''}
              ${item.gps ? '<span class="thumb-gps" title="Geotagged">📍</span>' : ''}
              ${item.video ? '<span class="thumb-video">▶ VIDEO</span>' : ''}
              <button type="button" class="thumb-add-btn" data-add="${item.id}">
                ${inTray ? '✓ In Tray' : '+ Add'}
              </button>
            </div>
          `;
        }).join('') +
      `</div>`;
    }

    mainEl.innerHTML = `
      <div class="gallery-header">
        <span class="gallery-title">${folder.name}</span>
        <span class="gallery-dates">${folder.dates} · ${items.length} shown</span>
      </div>
      ${gridHtml}
    `;

    mainEl.querySelectorAll('.thumb-card').forEach((card) => {
      card.addEventListener('click', (e) => {
        if (e.target.closest('.thumb-add-btn')) return;
        state.selectedId = card.dataset.id;
        renderAll();
      });
      card.addEventListener('dblclick', () => {
        state.selectedId = card.dataset.id;
        setView('viewer');
      });
    });

    mainEl.querySelectorAll('.thumb-add-btn').forEach((btn) => {
      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const id = btn.dataset.add;
        if (state.tray.includes(id)) {
          state.tray = state.tray.filter((x) => x !== id);
        } else {
          state.tray.push(id);
        }
        renderTray();
        renderGallery();
      });
    });
  }

  function getFilterCss() {
    const f = state.fixes;
    return `brightness(${f.brightness}%) contrast(${f.contrast}%) sepia(${f.warmth}%) grayscale(${f.bw ? 100 : 0}%)`;
  }

  function renderViewer() {
    const item = MEDIA.find((m) => m.id === state.selectedId) || MEDIA[0];
    mainEl.innerHTML = `
      <div class="viewer-layout">
        <div class="fixes-panel">
          <h4>Basic Fixes (Non-Destructive)</h4>
          <div class="fix-btn-grid">
            <button type="button" class="fix-btn" id="fix-lucky">I'm Feeling Lucky</button>
            <button type="button" class="fix-btn" id="fix-auto">Auto Contrast</button>
            <button type="button" class="fix-btn ${state.fixes.bw ? 'active' : ''}" id="fix-bw">Black &amp; White</button>
            <button type="button" class="fix-btn" id="fix-reset">Reset All</button>
          </div>
          <div class="fix-slider-group">
            <div class="fix-slider-label"><span>Fill Light / Brightness</span><span>${state.fixes.brightness}%</span></div>
            <input type="range" id="slider-bright" min="60" max="150" value="${state.fixes.brightness}" />
          </div>
          <div class="fix-slider-group">
            <div class="fix-slider-label"><span>Contrast</span><span>${state.fixes.contrast}%</span></div>
            <input type="range" id="slider-contrast" min="60" max="160" value="${state.fixes.contrast}" />
          </div>
          <div class="fix-slider-group">
            <div class="fix-slider-label"><span>Warmth</span><span>${state.fixes.warmth}%</span></div>
            <input type="range" id="slider-warmth" min="0" max="60" value="${state.fixes.warmth}" />
          </div>
          <p style="font-size:11px;color:#64748b;margin-top:12px;">
            Edits run on fast C++ LUTs and never modify your original file on disk.
          </p>
        </div>

        <div class="viewer-stage">
          <div class="viewer-photo-wrap">
            <img src="${item.src}" alt="${item.title}" id="viewer-active-img" style="filter: ${getFilterCss()};" />
          </div>
          <div class="viewer-exif-bar">
            <span><strong>${item.title}</strong> · ${item.place}</span>
            <span>${item.camera} · ${item.lens} · ${item.shutter} · ${item.iso} · ${item.size}</span>
          </div>
        </div>
      </div>
    `;

    const imgEl = document.getElementById('viewer-active-img');
    const updateImg = () => { imgEl.style.filter = getFilterCss(); };

    document.getElementById('fix-lucky').addEventListener('click', () => {
      state.fixes = { brightness: 108, contrast: 114, warmth: 10, bw: false };
      renderViewer();
    });
    document.getElementById('fix-auto').addEventListener('click', () => {
      state.fixes.contrast = 122;
      renderViewer();
    });
    document.getElementById('fix-bw').addEventListener('click', () => {
      state.fixes.bw = !state.fixes.bw;
      renderViewer();
    });
    document.getElementById('fix-reset').addEventListener('click', () => {
      state.fixes = { brightness: 100, contrast: 100, warmth: 0, bw: false };
      renderViewer();
    });
    document.getElementById('slider-bright').addEventListener('input', (e) => {
      state.fixes.brightness = Number(e.target.value);
      updateImg();
    });
    document.getElementById('slider-contrast').addEventListener('input', (e) => {
      state.fixes.contrast = Number(e.target.value);
      updateImg();
    });
    document.getElementById('slider-warmth').addEventListener('input', (e) => {
      state.fixes.warmth = Number(e.target.value);
      updateImg();
    });
  }

  function renderInspector() {
    const item = MEDIA.find((m) => m.id === state.selectedId) || MEDIA[0];
    mainEl.innerHTML = `
      <div class="inspector-layout">
        <div class="viewer-stage">
          <div class="viewer-photo-wrap">
            <img src="${item.src}" alt="${item.title}" />
          </div>
        </div>
        <div class="inspector-panel">
          <h4>Properties &amp; EXIF</h4>
          <table class="exif-table">
            <tr><td>Filename</td><td>${item.title}</td></tr>
            <tr><td>Camera</td><td>${item.camera}</td></tr>
            <tr><td>Lens</td><td>${item.lens}</td></tr>
            <tr><td>Exposure</td><td>${item.shutter}</td></tr>
            <tr><td>ISO</td><td>${item.iso}</td></tr>
            <tr><td>File Size</td><td>${item.size}</td></tr>
          </table>

          <h4>Location (OpenStreetMap)</h4>
          <div class="mini-map-card">
            <svg class="mini-map-roads" viewBox="0 0 260 155" preserveAspectRatio="none" aria-hidden="true">
              <path d="M0 40 Q 90 55 140 30 T 260 48" stroke="#ffffff" stroke-width="4" fill="none" />
              <path d="M20 155 Q 110 95 160 105 T 260 80" stroke="#ffffff" stroke-width="5" fill="none" />
              <path d="M125 0 L 138 155" stroke="#fde68a" stroke-width="3" fill="none" />
            </svg>
            <span class="mini-map-pin">📍 ${item.place}</span>
            <span class="mini-map-coords">${item.coords}</span>
          </div>
        </div>
      </div>
    `;
  }

  function renderStatus() {
    const item = MEDIA.find((m) => m.id === state.selectedId) || MEDIA[0];
    statusLeftEl.textContent = `1 selected · ${item.path}`;
  }

  function setView(viewName) {
    state.view = viewName;
    mainEl.scrollTop = 0;
    document.querySelectorAll('.showcase-tab').forEach((tab) => {
      const isActive = tab.dataset.view === viewName;
      tab.classList.toggle('active', isActive);
      tab.setAttribute('aria-selected', String(isActive));
    });
    renderAll();
  }

  function renderAll() {
    renderSidebar();
    renderTray();
    renderStatus();
    if (state.view === 'gallery') renderGallery();
    else if (state.view === 'viewer') renderViewer();
    else renderInspector();
  }

  // Event Listeners
  document.querySelectorAll('.showcase-tab').forEach((tab) => {
    tab.addEventListener('click', () => setView(tab.dataset.view));
  });

  document.querySelectorAll('.filter-pill').forEach((pill) => {
    pill.addEventListener('click', () => {
      const key = pill.dataset.filter;
      state.filters[key] = !state.filters[key];
      pill.classList.toggle('active', state.filters[key]);
      if (state.view !== 'gallery') setView('gallery');
      else renderGallery();
    });
  });

  searchInput.addEventListener('input', (e) => {
    state.search = e.target.value;
    if (state.view !== 'gallery') setView('gallery');
    else renderGallery();
  });

  zoomInput.addEventListener('input', (e) => {
    state.zoom = Number(e.target.value);
    if (state.view === 'gallery') renderGallery();
  });

  btnClearTray.addEventListener('click', () => {
    state.tray = [];
    renderTray();
    if (state.view === 'gallery') renderGallery();
  });

  // Initial render
  renderAll();
})();
