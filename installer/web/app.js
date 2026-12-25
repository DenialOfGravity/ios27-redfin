(() => {
  const TOKEN = document.querySelector('meta[name="installer-token"]')?.content || "";
  const $ = (id) => document.getElementById(id);

  let latestScan = null;
  let latestDevice = null;
  let jobRunning = false;

  const fmtSize = (n) => {
    if (!n) return "";
    if (n >= 1024 ** 3) return `${(n / 1024 ** 3).toFixed(2)} GiB`;
    if (n >= 1024 ** 2) return `${(n / 1024 ** 2).toFixed(1)} MiB`;
    if (n >= 1024) return `${(n / 1024).toFixed(1)} KiB`;
    return `${n} B`;
  };

  const esc = (s) =>
    String(s ?? "")
      .replaceAll("&", "&amp;")
      .replaceAll("<", "&lt;")
      .replaceAll(">", "&gt;")
      .replaceAll('"', "&quot;");

  async function apiGet(url) {
    const r = await fetch(url);
    const data = await r.json();
    if (!r.ok) throw new Error(data.error || `HTTP ${r.status}`);
    return data;
  }

  async function apiPost(url, body = {}) {
    const r = await fetch(url, {
      method: "POST",
      headers: {
        "Content-Type": "application/json",
        "X-Installer-Token": TOKEN,
      },
      body: JSON.stringify(body),
    });
    const data = await r.json();
    if (!r.ok) throw new Error(data.error || `HTTP ${r.status}`);
    return data;
  }

  function appendConsole(line) {
    const el = $("log-console");
    el.textContent += (el.textContent ? "\n" : "") + line;
    el.scrollTop = el.scrollHeight;
  }

  function setStepper(scan, job) {
    const s1 = $("step-1"), s2 = $("step-2"), s3 = $("step-3"), s4 = $("step-4");
    [s1, s2, s3, s4].forEach((s) => s.classList.remove("active", "done"));
    const ready = Boolean(scan?.can_build);
    const hasBuild = Boolean(scan?.last_build?.outputs?.boot_img);

    if (!ready) {
      s1.classList.add("active");
    } else if (job?.running && job.job_kind === "build") {
      s1.classList.add("done");
      s2.classList.add("done");
      s3.classList.add("active");
    } else if (hasBuild) {
      s1.classList.add("done");
      s2.classList.add("done");
      s3.classList.add("done");
      s4.classList.add("active");
    } else {
      s1.classList.add("done");
      s2.classList.add("active");
    }
  }

  function renderScan(scan) {
    latestScan = scan;
    $("lbl-inputs-dir").textContent = scan.paths.inputs_dir;
    $("lbl-output-dir").textContent = scan.paths.output_dir;

    // Disk pill & Work cache cleanup button
    const disk = scan.disk;
    const dp = $("disk-pill");
    dp.textContent = `${disk.free_gb} GiB free`;
    dp.className = `pill ${disk.ok ? "pill-ok" : "pill-warn"}`;

    const cw = $("btn-clean-work");
    const cacheBytes = scan.work_cache_bytes || 0;
    if (cacheBytes > 1024 * 1024) {
      cw.textContent = `Clear Cache (${fmtSize(cacheBytes)})`;
      cw.classList.remove("hidden");
      cw.disabled = jobRunning;
    } else {
      cw.classList.add("hidden");
    }

    // Readiness pill
    const rp = $("readiness-pill");
    if (scan.can_build) {
      rp.textContent = "All Required Files Ready";
      rp.className = "pill pill-ok";
    } else {
      rp.textContent = `${scan.required_missing.length} Required Missing`;
      rp.className = "pill pill-err";
    }

    // Touch ID badge
    const tb = $("touchid-badge");
    if (scan.touchid_available) {
      tb.textContent = "Touch ID: Ready";
      tb.className = "pill pill-ok";
    } else {
      tb.textContent = "Touch ID: Optional (not added)";
      tb.className = "pill pill-muted";
    }

    // Warnings
    const wb = $("warnings-box");
    if (scan.warnings?.length) {
      wb.innerHTML = scan.warnings.map((w) => `<div>⚠ ${esc(w)}</div>`).join("");
      wb.classList.remove("hidden");
    } else {
      wb.classList.add("hidden");
    }

    // Unrecognized
    const ub = $("unrecognized-box");
    if (scan.unrecognized?.length) {
      ub.innerHTML =
        "<strong>Unrecognized / mismatched files:</strong>" +
        scan.unrecognized
          .map((u) => `<div>• <code>${esc(u.path)}</code> — ${esc(u.details?.reason || u.kind)}</div>`)
          .join("");
      ub.classList.remove("hidden");
    } else {
      ub.classList.add("hidden");
    }

    // Slots checklist
    const sl = $("slots-list");
    sl.innerHTML = scan.slots
      .map((s) => {
        let cls = "slot-item";
        let pillCls = "pill-muted";
        let pillText = s.required ? "REQUIRED" : "OPTIONAL";
        if (s.status === "ready") {
          cls += " ready";
          pillCls = "pill-ok";
          pillText = "READY";
        } else if (s.status === "partial" || s.status === "warning") {
          cls += " partial";
          pillCls = "pill-warn";
          pillText = s.status.toUpperCase();
        } else if (s.required) {
          cls += " missing-req";
          pillCls = "pill-err";
          pillText = "MISSING (REQUIRED)";
        }

        const filesHtml = (s.artifacts || [])
          .map((a) => {
            const isLocal = a.kind === "oss_local" || a.details?.auto_detected;
            const rmBtn = isLocal
              ? ""
              : `<button class="link-btn btn-rm-art" data-path="${esc(a.path)}" title="Remove or unlink">Remove</button>`;
            return `<div class="slot-file-row">
              <span class="slot-file-path" title="${esc(a.path)}">${esc(a.path)} ${a.size_bytes ? "(" + fmtSize(a.size_bytes) + ")" : ""}</span>
              ${rmBtn}
            </div>`;
          })
          .join("");

        const showGuide = s.status !== "ready";
        const guideHtml = showGuide
          ? `<div class="slot-guide">
               <div><strong>How to get it:</strong> ${esc(s.where_to_get)}</div>
               <div class="muted" style="margin-top:4px"><strong>Enables:</strong> ${esc(s.enables)}</div>
             </div>`
          : "";

        return `<div class="${cls}">
          <div class="slot-top">
            <div class="slot-title">${esc(s.title)}</div>
            <span class="pill ${pillCls}">${pillText}</span>
          </div>
          <div class="slot-meta">${esc(s.note || s.summary)}</div>
          ${filesHtml ? `<div class="slot-files">${filesHtml}</div>` : ""}
          ${guideHtml}
        </div>`;
      })
      .join("");

    sl.querySelectorAll(".btn-rm-art").forEach((btn) => {
      btn.addEventListener("click", async () => {
        const p = btn.getAttribute("data-path");
        try {
          const res = await apiPost("/api/remove-path", { path: p, delete_in_inputs: true });
          renderScan(res.scan);
        } catch (e) {
          appendConsole(`Remove error: ${e.message}`);
        }
      });
    });

    // Host tools
    const okCount = scan.tools.filter((t) => t.available).length;
    const tp = $("tools-pill");
    tp.textContent = `${okCount}/${scan.tools.length} available`;
    tp.className = `pill ${okCount >= 6 ? "pill-ok" : "pill-warn"}`;
    $("tools-list").innerHTML = scan.tools
      .map(
        (t) => `<div class="tool-chip">
          <div class="tool-chip-head">
            <span>${esc(t.name)}</span>
            <span style="color:${t.available ? "var(--green)" : "var(--amber)"}">${t.available ? "OK" : "MISSING"}</span>
          </div>
          <div class="muted">${esc(t.available ? t.path : t.install_hint)}</div>
        </div>`
      )
      .join("");

    // Outputs
    renderOutputs(scan.last_build);

    // Enable Build button
    $("btn-build").disabled = !scan.can_build || jobRunning;
    setStepper(scan, { running: jobRunning });
  }

  function renderOutputs(summary) {
    const ol = $("outputs-list");
    const op = $("outputs-pill");
    const hasOut = Boolean(summary?.outputs?.boot_img);
    $("btn-flash-ram").disabled = !hasOut || jobRunning;
    $("btn-flash-push").disabled = !summary?.outputs?.twrp_zip || jobRunning;
    $("btn-flash-full").disabled = !hasOut || jobRunning;

    if (!hasOut) {
      op.textContent = "No build yet";
      op.className = "pill pill-muted";
      ol.innerHTML =
        'Complete a build to get your TWRP-flashable ZIP and AVB-signed Pixel 5 <code>boot.img</code>.';
      return;
    }

    op.textContent = `iOS ${summary.ios_version} (${summary.partition})`;
    op.className = "pill pill-ok";
    const outs = summary.outputs;
    const rows = [];
    if (outs.twrp_zip) {
      rows.push(
        `<div class="output-row">
          <div class="out-title">TWRP Flashable ZIP (${fmtSize(outs.twrp_zip.size_bytes)})</div>
          <div class="out-path">${esc(outs.twrp_zip.path)}</div>
          <div class="small muted">Copy to Pixel 5 / USB-OTG and flash in TWRP, or click "Push TWRP ZIP to Phone".</div>
        </div>`
      );
    }
    if (outs.boot_img) {
      rows.push(
        `<div class="output-row">
          <div class="out-title">AVB Boot Image (${fmtSize(outs.boot_img.size_bytes)})</div>
          <div class="out-path">${esc(outs.boot_img.path)}</div>
          <div class="small muted">SHA-256: <code>${esc(outs.boot_img.sha256.slice(0, 24))}…</code> · Touch ID: ${summary.touchid_enabled ? "Enabled" : "Disabled"}</div>
        </div>`
      );
    }
    if (outs.rootfs_img) {
      rows.push(
        `<div class="output-row">
          <div class="out-title">Native APFS Rootfs (${fmtSize(outs.rootfs_img.size_bytes)})</div>
          <div class="out-path">${esc(outs.rootfs_img.path)}</div>
        </div>`
      );
    }
    if (outs.sparse_img) {
      rows.push(
        `<div class="output-row">
          <div class="out-title">Android Sparse Image (${fmtSize(outs.sparse_img.sparse_bytes)})</div>
          <div class="out-path">${esc(outs.sparse_img.path)}</div>
        </div>`
      );
    }
    ol.innerHTML = rows.join("");
  }

  function renderDevice(dev) {
    latestDevice = dev;
    const dot = $("device-dot");
    const title = $("device-title");
    const sub = $("device-sub");
    dot.className = "device-dot";
    if (dev.connected && dev.is_redfin) {
      dot.classList.add("ok");
      title.textContent = `Google Pixel 5 (${dev.mode.toUpperCase()}) · slot ${dev.slot || "?"}`;
      const partInfo = Object.entries(dev.partitions || {})
        .map(([k, v]) => `${k}: ${fmtSize(v)}`)
        .join(" · ");
      sub.textContent = partInfo ? `${dev.note} (${partInfo})` : dev.note;
    } else if (dev.connected) {
      dot.classList.add("warn");
      title.textContent = `Unsupported device: ${dev.product || "unknown"}`;
      sub.textContent = dev.note;
    } else {
      title.textContent = "No Pixel 5 detected";
      sub.textContent = dev.note;
    }
  }

  async function refreshAll() {
    try {
      const [scan, dev] = await Promise.all([apiGet("/api/status"), apiGet("/api/device")]);
      renderScan(scan);
      renderDevice(dev);
    } catch (e) {
      appendConsole(`Refresh failed: ${e.message}`);
    }
  }

  // ---- Streamed large-file uploads (supports 10+ GiB IPSW drag-and-drop) ----
  async function uploadFiles(fileEntries) {
    if (!fileEntries.length) return;
    const box = $("upload-progress");
    const bar = $("upload-bar");
    const lbl = $("upload-label");
    box.classList.remove("hidden");

    const totalBytes = fileEntries.reduce((acc, x) => acc + x.file.size, 0);
    let doneBytes = 0;

    for (let i = 0; i < fileEntries.length; i++) {
      const { file, relPath } = fileEntries[i];
      await new Promise((resolve, reject) => {
        const xhr = new XMLHttpRequest();
        xhr.open("POST", `/api/upload?filename=${encodeURIComponent(relPath)}`);
        xhr.setRequestHeader("X-Installer-Token", TOKEN);
        xhr.setRequestHeader("Content-Type", "application/octet-stream");
        xhr.upload.onprogress = (ev) => {
          const cur = doneBytes + ev.loaded;
          const pct = totalBytes > 0 ? Math.min(100, Math.round((cur / totalBytes) * 100)) : 100;
          bar.style.width = `${pct}%`;
          lbl.textContent = `Transferring (${i + 1}/${fileEntries.length}): ${relPath} — ${fmtSize(ev.loaded)} / ${fmtSize(file.size)} (${pct}%)`;
        };
        xhr.onload = () => {
          doneBytes += file.size;
          if (xhr.status >= 200 && xhr.status < 300) {
            try {
              const res = JSON.parse(xhr.responseText);
              if (res.scan) renderScan(res.scan);
            } catch (_) {}
            resolve();
          } else {
            reject(new Error(`Upload failed (${xhr.status}): ${xhr.responseText}`));
          }
        };
        xhr.onerror = () => reject(new Error("Network error while uploading file."));
        xhr.send(file);
      });
    }

    lbl.textContent = `Added ${fileEntries.length} file(s).`;
    setTimeout(() => box.classList.add("hidden"), 2500);
    await refreshAll();
  }

  async function collectDroppedEntries(dataTransfer) {
    const out = [];
    const items = Array.from(dataTransfer.items || []);
    const walkEntry = (entry, prefix = "") =>
      new Promise((resolve) => {
        if (entry.isFile) {
          entry.file(
            (f) => {
              out.push({ file: f, relPath: prefix ? `${prefix}/${f.name}` : f.name });
              resolve();
            },
            () => resolve()
          );
        } else if (entry.isDirectory) {
          const reader = entry.createReader();
          const readAll = () => {
            reader.readEntries(async (entries) => {
              if (!entries.length) return resolve();
              for (const child of entries) {
                await walkEntry(child, prefix ? `${prefix}/${entry.name}` : entry.name);
              }
              readAll();
            });
          };
          readAll();
        } else {
          resolve();
        }
      });

    if (items.length && typeof items[0].webkitGetAsEntry === "function") {
      for (const item of items) {
        const entry = item.webkitGetAsEntry();
        if (entry) await walkEntry(entry);
      }
      return out;
    }
    return Array.from(dataTransfer.files || []).map((f) => ({ file: f, relPath: f.webkitRelativePath || f.name }));
  }

  // ---- SSE live build/job stream ----
  function connectEvents() {
    const es = new EventSource("/api/events");
    es.onmessage = (ev) => {
      try {
        const msg = JSON.parse(ev.data);
        if (msg.type === "snapshot" && msg.job) {
          applyJobSnapshot(msg.job);
        } else if (msg.type === "start") {
          jobRunning = true;
          $("log-console").textContent = "";
          $("job-pill").textContent = `Running: ${msg.job_kind}`;
          $("job-pill").className = "pill pill-warn";
          $("job-bar").style.width = "3%";
          $("btn-build").disabled = true;
          setStepper(latestScan, { running: true, job_kind: msg.job_kind });
        } else if (msg.type === "stage") {
          $("job-bar").style.width = `${msg.percent}%`;
          $("job-msg").textContent = msg.message;
        } else if (msg.type === "log") {
          appendConsole(msg.line);
        } else if (msg.type === "done") {
          jobRunning = false;
          $("job-bar").style.width = "100%";
          $("job-pill").textContent = "Complete";
          $("job-pill").className = "pill pill-ok";
          $("job-msg").textContent = `${msg.job_kind} finished successfully!`;
          refreshAll();
        } else if (msg.type === "error") {
          jobRunning = false;
          $("job-pill").textContent = "Failed";
          $("job-pill").className = "pill pill-err";
          $("job-msg").textContent = msg.error;
          refreshAll();
        }
      } catch (_) {}
    };
  }

  function applyJobSnapshot(job) {
    jobRunning = Boolean(job.running);
    $("job-bar").style.width = `${job.percent || 0}%`;
    $("job-msg").textContent = job.message || "Waiting to start…";
    if (job.logs?.length) {
      $("log-console").textContent = job.logs.join("\n");
      $("log-console").scrollTop = $("log-console").scrollHeight;
    }
    const jp = $("job-pill");
    if (job.running) {
      jp.textContent = `Running: ${job.job_kind}`;
      jp.className = "pill pill-warn";
    } else if (job.stage === "done") {
      jp.textContent = "Complete";
      jp.className = "pill pill-ok";
    } else if (job.stage === "error") {
      jp.textContent = "Failed";
      jp.className = "pill pill-err";
    }
  }

  // ---- Wire UI controls ----
  const dz = $("dropzone");
  ["dragenter", "dragover"].forEach((ev) =>
    dz.addEventListener(ev, (e) => {
      e.preventDefault();
      dz.classList.add("dragover");
    })
  );
  ["dragleave", "drop"].forEach((ev) =>
    dz.addEventListener(ev, (e) => {
      e.preventDefault();
      dz.classList.remove("dragover");
    })
  );
  dz.addEventListener("drop", async (e) => {
    try {
      const files = await collectDroppedEntries(e.dataTransfer);
      await uploadFiles(files);
    } catch (err) {
      appendConsole(`Drop error: ${err.message}`);
    }
  });

  $("file-picker").addEventListener("change", async (e) => {
    const files = Array.from(e.target.files || []).map((f) => ({ file: f, relPath: f.name }));
    e.target.value = "";
    try {
      await uploadFiles(files);
    } catch (err) {
      appendConsole(`Upload error: ${err.message}`);
    }
  });

  $("folder-picker").addEventListener("change", async (e) => {
    const files = Array.from(e.target.files || []).map((f) => ({
      file: f,
      relPath: f.webkitRelativePath || f.name,
    }));
    e.target.value = "";
    try {
      await uploadFiles(files);
    } catch (err) {
      appendConsole(`Folder upload error: ${err.message}`);
    }
  });

  $("btn-link-path").addEventListener("click", async () => {
    const val = $("link-path-input").value.trim();
    if (!val) return;
    try {
      const res = await apiPost("/api/add-path", { path: val });
      $("link-path-input").value = "";
      renderScan(res.scan);
    } catch (e) {
      appendConsole(`Link path error: ${e.message}`);
    }
  });

  $("btn-refresh").addEventListener("click", refreshAll);
  $("btn-clean-work").addEventListener("click", async () => {
    try {
      const res = await apiPost("/api/clean-work");
      appendConsole(`Cleared temporary work cache (${fmtSize(res.freed_bytes || 0)} freed).`);
      if (res.scan) renderScan(res.scan);
    } catch (e) {
      appendConsole(`Clear cache error: ${e.message}`);
    }
  });
  $("btn-probe-usb").addEventListener("click", async () => {
    try {
      renderDevice(await apiGet("/api/device"));
    } catch (e) {
      appendConsole(`USB detect error: ${e.message}`);
    }
  });

  $("opt-size-gb").addEventListener("input", (e) => {
    $("opt-size-label").textContent = `${e.target.value} GiB`;
  });

  $("btn-save-ssh").addEventListener("click", async () => {
    const key = $("opt-ssh-key").value.trim();
    if (!key) return;
    try {
      const res = await apiPost("/api/save-ssh-key", { key });
      $("opt-ssh-key").value = "";
      renderScan(res.scan);
    } catch (e) {
      appendConsole(`SSH key error: ${e.message}`);
    }
  });

  $("btn-pull-device").addEventListener("click", async () => {
    try {
      await apiPost("/api/pull-device", { dry_run: false });
    } catch (e) {
      appendConsole(`Pull failed: ${e.message}`);
    }
  });

  $("btn-boot-twrp").addEventListener("click", async () => {
    try {
      await apiPost("/api/boot-twrp", { dry_run: false });
    } catch (e) {
      appendConsole(`Boot TWRP failed: ${e.message}`);
    }
  });

  $("btn-build").addEventListener("click", async () => {
    try {
      await apiPost("/api/build", {
        partition: $("opt-partition").value,
        apfs_size_gb: Number($("opt-size-gb").value),
        enable_touchid: $("opt-touchid").checked,
        make_twrp_zip: $("opt-twrp-zip").checked,
        make_sparse_img: $("opt-sparse").checked,
        auto_clean: $("opt-auto-clean").checked,
        keep_raw_apfs: $("opt-keep-apfs").checked,
        extra_bootargs: $("opt-bootargs").value.trim(),
      });
    } catch (e) {
      appendConsole(`Build start failed: ${e.message}`);
    }
  });

  // Flash buttons
  $("btn-flash-ram").addEventListener("click", async () => {
    try {
      await apiPost("/api/flash", { mode: "ram-boot", dry_run: false });
    } catch (e) {
      appendConsole(`RAM-boot failed: ${e.message}`);
    }
  });

  $("btn-flash-push").addEventListener("click", async () => {
    try {
      await apiPost("/api/flash", { mode: "push-twrp-zip", dry_run: false });
    } catch (e) {
      appendConsole(`Push TWRP ZIP failed: ${e.message}`);
    }
  });

  // Direct Flash confirmation modal
  const updateFlashModalBtn = () => {
    const part = latestScan?.last_build?.partition || $("opt-partition").value || "userdata";
    const phrase = `FLASH ${part}`;
    const isDry = $("flash-dry-run").checked;
    $("btn-flash-confirm").disabled = !isDry && $("flash-confirm-input").value.trim() !== phrase;
  };

  $("btn-flash-full").addEventListener("click", () => {
    const part = latestScan?.last_build?.partition || $("opt-partition").value || "userdata";
    $("flash-confirm-part").textContent = part;
    $("flash-confirm-phrase").textContent = `FLASH ${part}`;
    $("flash-confirm-input").value = "";
    $("flash-dry-run").checked = false;
    updateFlashModalBtn();
    $("modal-flash").classList.remove("hidden");
  });
  $("flash-confirm-input").addEventListener("input", updateFlashModalBtn);
  $("flash-dry-run").addEventListener("change", updateFlashModalBtn);
  $("btn-flash-cancel").addEventListener("click", () => $("modal-flash").classList.add("hidden"));
  $("btn-flash-confirm").addEventListener("click", async () => {
    const dry = $("flash-dry-run").checked;
    $("modal-flash").classList.add("hidden");
    try {
      await apiPost("/api/flash", { mode: "flash-full", confirmed: !dry, dry_run: dry });
    } catch (e) {
      appendConsole(`Flash error: ${e.message}`);
    }
  });

  // Directories modal
  $("btn-edit-dirs").addEventListener("click", () => {
    if (!latestScan) return;
    $("in-dir-inputs").value = latestScan.paths.inputs_dir;
    $("in-dir-output").value = latestScan.paths.output_dir;
    $("in-dir-work").value = latestScan.paths.work_dir;
    $("modal-dirs").classList.remove("hidden");
  });
  $("btn-dirs-cancel").addEventListener("click", () => $("modal-dirs").classList.add("hidden"));
  $("btn-dirs-save").addEventListener("click", async () => {
    try {
      const res = await apiPost("/api/set-dirs", {
        inputs_dir: $("in-dir-inputs").value.trim(),
        output_dir: $("in-dir-output").value.trim(),
        work_dir: $("in-dir-work").value.trim(),
      });
      $("modal-dirs").classList.add("hidden");
      renderScan(res.scan);
    } catch (e) {
      appendConsole(`Set dirs error: ${e.message}`);
    }
  });

  // Pack OSS modal
  $("btn-oss-modal").addEventListener("click", () => $("modal-oss").classList.remove("hidden"));
  $("btn-oss-cancel").addEventListener("click", () => $("modal-oss").classList.add("hidden"));
  $("btn-oss-run").addEventListener("click", async () => {
    const filename = $("oss-filename").value.trim() || "ios27-redfin-oss.tar.gz";
    $("modal-oss").classList.add("hidden");
    try {
      await apiPost("/api/pack-oss", { filename });
    } catch (e) {
      appendConsole(`Pack OSS error: ${e.message}`);
    }
  });

  connectEvents();
  refreshAll();
})();
