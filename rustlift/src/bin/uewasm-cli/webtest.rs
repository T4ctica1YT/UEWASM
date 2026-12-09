//! `uewasm-cli test`: a web build in a headless browser, checked for a graphics context, frames, errors and a screen
//! that isn't blank.
use crate::cdp::{self, Browser};
use crate::util::*;
use serde_json::{json, Value};
use std::path::Path;
use std::time::{Duration, Instant};

const PROBE: &str = r#"
(() => {
  const s = window.__uewasm = { contexts: [], frames: 0, start: performance.now() };
  const get = HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.getContext = function (t, a) {
    const c = get.call(this, t, a);
    if (c && !s.contexts.includes(t)) s.contexts.push(t);
    return c;
  };
  if (navigator.gpu) {
    const req = navigator.gpu.requestAdapter.bind(navigator.gpu);
    navigator.gpu.requestAdapter = (...x) => { s.contexts.push("webgpu"); return req(...x); };
  }
  const tick = () => { s.frames++; requestAnimationFrame(tick); };
  requestAnimationFrame(tick);
})();
"#;

const FATAL: &[&str] = &["abort(", "out of memory", "runtimeerror", "uncaught", "failed to compile", "webgl context lost", "exception thrown"];

pub fn run(build_dir: &Path, seconds: u64, report_dir: Option<&Path>, query: &str, press: &str, init: &str) -> Res<Value> {
    let mut keys = vec![];
    for p in press.split(',').map(str::trim).filter(|p| !p.is_empty()) {
        let (t, k) = p.split_once(':').ok_or(format!("--press: {p} is not seconds:key"))?;
        keys.push((t.parse::<f64>().map_err(|_| format!("--press: bad time {t}"))?, key_info(k)?));
    }
    keys.sort_by(|a, b| b.0.total_cmp(&a.0));
    let build_dir = std::fs::canonicalize(build_dir).map_err(|e| format!("{}: {e}", build_dir.display()))?;
    let read = |p: &Path| std::fs::read_to_string(p).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok());
    // a build folder's web/ beside the options it was built with (renderer: WebGPU needs its browser flags)
    let info = read(&build_dir.join("uewasm.json")).or_else(|| build_dir.parent().and_then(|p| read(&p.join("options.json")))).unwrap_or(json!({}));
    let srv = cdp::Server::start(&rust_tool("uewserve", &mut |l| println!("{l}"))?, &build_dir, &[])?;
    let q = query.trim_start_matches('?');
    let url = format!("http://localhost:{}/index.html{}{q}", srv.port, if q.is_empty() { "" } else { "?" });
    let mut result = json!({"url": url, "build": info.get("build"), "passed": false});
    let mut b = Browser::launch(&cdp::default_args(info["renderer"].as_str() == Some("webgpu")))?;
    let r = (|| -> Res<()> {
        let mut page = b.new_page(1280, 720)?;
        page.add_init_script(&mut b, PROBE)?;
        if !init.is_empty() {
            page.add_init_script(&mut b, init)?;
        }
        let t0 = Instant::now();
        page.goto(&mut b, &url, Duration::from_secs(120))?;
        let (mut fatal, mut last, mut fps) = (None::<String>, (0f64, Instant::now()), vec![]);
        let mut stalled = 0f64;
        last.1 = t0;
        while t0.elapsed().as_secs() < seconds {
            page.wait(&mut b, Duration::from_secs(2))?;
            while keys.last().is_some_and(|k| t0.elapsed().as_secs_f64() >= k.0) {
                let (t, (key, code, vk)) = keys.pop().unwrap();
                if let Some(rd) = report_dir {
                    let _ = std::fs::create_dir_all(rd);
                    if let Ok(s) = page.screenshot(&mut b) {
                        let _ = std::fs::write(rd.join(format!("before-{t}s-{key}.png")), s);
                    }
                }
                page.key(&mut b, key, code, vk)?;
                page.console.push(format!("[test] pressed {key} at {:.1} s", t0.elapsed().as_secs_f64()));
            }
            let ts = Instant::now();
            let Ok(frames) = page.eval_for(&mut b, "window.__uewasm ? window.__uewasm.frames : 0", Duration::from_secs(15)) else {
                stalled += ts.elapsed().as_secs_f64();
                continue;
            };
            let frames = frames.as_f64().unwrap_or(0.0);
            let now = Instant::now();
            fps.push((frames - last.0) / now.duration_since(last.1).as_secs_f64().max(1e-3));
            last = (frames, now);
            if let Some(bad) = page.console.iter().chain(page.errors.iter()).find(|l| FATAL.iter().any(|k| l.to_lowercase().contains(k))) {
                fatal = Some(bad.clone());
                break;
            }
        }
        let state = page.eval_for(&mut b, "window.__uewasm || {}", Duration::from_secs(30)).unwrap_or(json!({}));
        let shot = page.screenshot(&mut b).unwrap_or_default();
        let variance = if shot.is_empty() { 0.0 } else { cdp::png_variance(&shot) };
        result["stalled_seconds"] = json!(stalled.round());
        let tail: Vec<f64> = fps.iter().rev().take(10).copied().collect();
        let contexts = state["contexts"].clone();
        result["seconds"] = json!((t0.elapsed().as_secs_f64() * 10.0).round() / 10.0);
        result["contexts"] = if contexts.is_array() { contexts } else { json!([]) };
        result["fps_avg"] = json!((tail.iter().sum::<f64>() / tail.len().max(1) as f64 * 10.0).round() / 10.0);
        result["screen_variance"] = json!((variance * 10.0).round() / 10.0);
        result["fatal"] = json!(fatal);
        result["page_errors"] = json!(page.errors.iter().take(20).collect::<Vec<_>>());
        result["failed_requests"] = json!(page.failed.iter().take(20).collect::<Vec<_>>());
        result["console_tail"] = json!(page.console.iter().rev().take(40).rev().collect::<Vec<_>>());
        let m = Metrics::from_console(&page.console);
        result["mem_used_mb"] = json!(m.mem_used_mb);
        result["mem_peak_mb"] = json!(m.mem_peak_mb);
        result["wasm_mb"] = json!(m.wasm_mb);
        result["runtime_heap_mb"] = json!(m.runtime_heap_mb);
        result["shaders"] = json!(m.shaders);
        result["hitches"] = json!(m.hitches);
        result["draws_max"] = json!(m.draws_max);
        result["game_fps"] = json!(m.game_fps);
        result["cache_mb"] = json!(m.cache_mb);
        result["cache_max_mb"] = json!(m.cache_max_mb);
        result["downloaded_mb"] = json!(m.downloaded_mb);
        result["refetched_mb"] = json!(m.refetched_mb);
        result["first_present_s"] = json!(m.first_present_s);
        result["module_mb"] = json!(mb(module_bytes(&build_dir)));
        result["package_mb"] = json!(mb(dir_bytes(&build_dir)));
        result["passed"] = json!(result["contexts"].as_array().map_or(false, |a| !a.is_empty()) && fatal.is_none() && page.errors.is_empty() && variance > 20.0);
        if let Some(rd) = report_dir {
            std::fs::create_dir_all(rd).map_err(|e| e.to_string())?;
            std::fs::write(rd.join("screenshot.png"), &shot).map_err(|e| e.to_string())?;
            std::fs::write(rd.join("report.json"), serde_json::to_string_pretty(&result).unwrap()).map_err(|e| e.to_string())?;
            let mut lines = page.console.clone();
            lines.extend(page.errors.iter().map(|e| format!("[pageerror] {e}")));
            std::fs::write(rd.join("console.txt"), lines.join("\n")).map_err(|e| e.to_string())?;
        }
        Ok(())
    })();
    b.close();
    drop(srv);
    r?;
    Ok(result)
}

fn key_info(k: &str) -> Res<(&'static str, &'static str, u32)> {
    Ok(match k.to_ascii_lowercase().as_str() {
        "enter" => ("Enter", "Enter", 13),
        "space" => (" ", "Space", 32),
        "escape" | "esc" => ("Escape", "Escape", 27),
        "up" => ("ArrowUp", "ArrowUp", 38),
        "down" => ("ArrowDown", "ArrowDown", 40),
        "left" => ("ArrowLeft", "ArrowLeft", 37),
        "right" => ("ArrowRight", "ArrowRight", 39),
        "tab" => ("Tab", "Tab", 9),
        _ => return Err(format!("--press: unknown key {k} (enter, space, escape, tab, up, down, left, right)")),
    })
}

/// the numbers the runtime logs every 600 frames, plus the first frame and the hitches: what the debug panel
/// shows, in a form `--baseline` compares run to run
#[derive(Default)]
struct Metrics {
    mem_used_mb: Option<u64>,
    mem_peak_mb: Option<u64>,
    wasm_mb: Option<u64>,
    runtime_heap_mb: Option<u64>,
    shaders: Option<u64>,
    hitches: Option<u64>,
    draws_max: Option<u64>,
    game_fps: Option<f64>,
    first_present_s: Option<f64>,
    cache_mb: Option<u64>,
    cache_max_mb: Option<u64>,
    downloaded_mb: Option<u64>,
    refetched_mb: Option<u64>,
}

/// a line can repeat (the 600-frame block, the file cache): keep the largest, and keep "never logged" as None
fn bump(slot: &mut Option<u64>, v: Option<u64>) {
    if let Some(v) = v {
        let cur = *slot;
        *slot = Some(cur.map_or(v, |x| x.max(v)));
    }
}

fn number_before(s: &str, key: &str) -> Option<f64> {
    let end = s.find(key)?;
    let head = &s[..end];
    let start = head.rfind(|c: char| !(c.is_ascii_digit() || c == '.')).map_or(0, |i| i + 1);
    head[start..].parse().ok()
}

fn number_after(s: &str, key: &str) -> Option<u64> {
    let rest = &s[s.find(key)? + key.len()..];
    rest.trim_start().chars().take_while(|c| c.is_ascii_digit()).collect::<String>().parse().ok()
}

fn seconds_after(s: &str, key: &str) -> Option<f64> {
    let rest = &s[s.find(key)? + key.len()..];
    rest.trim_start().chars().take_while(|c| c.is_ascii_digit() || *c == '.').collect::<String>().parse().ok()
}

impl Metrics {
    fn from_console(lines: &[String]) -> Metrics {
        let mut m = Metrics::default();
        for l in lines {
            if l.contains("[mem] game memory ") {
                bump(&mut m.mem_used_mb, number_after(l, "game memory "));
                bump(&mut m.mem_peak_mb, number_after(l, "in use, "));
                bump(&mut m.wasm_mb, number_after(l, "wasm memory "));
            } else if l.contains("[mem] runtime heap ") {
                bump(&mut m.runtime_heap_mb, number_after(l, "runtime heap "));
                bump(&mut m.shaders, number_after(l, "excluded); "));
            } else if l.contains("[hitch]") {
                m.hitches = Some(m.hitches.unwrap_or(0) + 1);
            } else if l.contains("[webgpu] per frame: ") {
                bump(&mut m.draws_max, number_after(l, "per frame: "));
            } else if l.contains("[fps] ") {
                m.game_fps = number_before(l, " fps");
            } else if l.contains("[files] cache ") {
                bump(&mut m.cache_mb, number_after(l, "cache "));
                bump(&mut m.cache_max_mb, number_after(l, " MB of "));
                bump(&mut m.downloaded_mb, number_after(l, "MB; "));
                bump(&mut m.refetched_mb, number_after(l, " MB downloaded, "));
            }
            if m.first_present_s.is_none() {
                m.first_present_s = seconds_after(l, "[frame] first present at ");
            }
        }
        m
    }
}

fn dir_bytes(p: &Path) -> u64 {
    std::fs::read_dir(p).into_iter().flatten().flatten().map(|e| match e.metadata() {
        Ok(md) if md.is_dir() => dir_bytes(&e.path()),
        Ok(md) => md.len(),
        Err(_) => 0,
    }).sum()
}

fn module_bytes(p: &Path) -> u64 {
    std::fs::read_dir(p).into_iter().flatten().flatten()
        .filter(|e| e.file_name().to_string_lossy().starts_with("game.wasm"))
        .filter_map(|e| e.metadata().ok()).map(|m| m.len()).sum()
}

fn mb(bytes: u64) -> f64 { (bytes as f64 / 1048576.0 * 10.0).round() / 10.0 }

/// what changed against an earlier report.json: the plan's test loop (keep a change only when this agrees)
pub fn compare(base: &Value, new: &Value) -> String {
    let mut out = vec!["Against the baseline:".to_string()];
    // the plan's keep gates: a failing or blank run is never an improvement, whatever the numbers say
    if new["passed"].as_bool() == Some(false) && base["passed"].as_bool() != Some(false) {
        out.push("  FAILED: this run did not pass (no context, a fatal error, page errors or a blank screen)".to_string());
    }
    let base_errs: Vec<&str> = base["page_errors"].as_array().map(|a| a.iter().filter_map(|v| v.as_str()).collect()).unwrap_or_default();
    for e in new["page_errors"].as_array().into_iter().flatten().filter_map(|v| v.as_str()).take(3) {
        if !base_errs.contains(&e) {
            out.push(format!("  WORSE: new page error: {}", e.chars().take(120).collect::<String>()));
        }
    }
    if let (Some(a), Some(b)) = (base["stalled_seconds"].as_f64(), new["stalled_seconds"].as_f64()) {
        if b > a + 1.0 {
            out.push(format!("  WORSE: page unresponsive {a:.0} s -> {b:.0} s"));
        }
    }
    if let (Some(a), Some(b)) = (base["screen_variance"].as_f64(), new["screen_variance"].as_f64()) {
        if b < 20.0 && a >= 20.0 {
            out.push("  WORSE: the screen went blank (variance fell below 20)".to_string());
        }
    }
    // (key, label, higher is better)
    let rows: [(&str, &str, bool); 9] = [
        ("fps_avg", "frame rate", true),
        ("mem_peak_mb", "peak game memory (MB)", false),
        ("wasm_mb", "wasm memory (MB)", false),
        ("runtime_heap_mb", "runtime heap (MB)", false),
        ("first_present_s", "first frame (s)", false),
        ("hitches", "hitches", false),
        ("game_fps", "game fps (600-frame)", true),
        ("refetched_mb", "re-downloaded (MB)", false),
        ("package_mb", "package (MB)", false),
    ];
    let failed = new["passed"].as_bool() == Some(false);
    for (k, label, higher) in rows {
        let (Some(a), Some(b)) = (base[k].as_f64(), new[k].as_f64()) else { continue };
        let d = b - a;
        // a failed run's numbers mean nothing (it may have stopped early, which looks like a drop): no verdicts
        let verdict = if failed { "n/a" } else if d.abs() < 0.05 { "same" } else if (d > 0.0) == higher { "better" } else { "WORSE" };
        out.push(format!("  {label:<24}{a:>9.1} -> {b:>9.1}  ({d:+.1}) {verdict}"));
    }
    out.join("\n")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lines(v: &[&str]) -> Vec<String> { v.iter().map(|s| s.to_string()).collect() }

    #[test]
    fn metrics_read_the_runtime_lines() {
        let c = lines(&[
            "[log] [mem] game memory 4030 MB in use, 6568 MB at most, of 7168 MB; wasm memory 7504 MB",
            "[log] [mem] runtime heap 336 MB (game memory excluded); 16766 shaders, 13998 distinct (45 MB bytecode, 40 MB distinct; 256 drawn so far, 2 MB reflection), buffer shadows 28 MB, 3815 buffers and textures (11 MB of records)",
            "[log] [hitch] 220 ms frame: 12 new shaders, 9 new pipelines",
            "[log] [hitch] 180 ms frame: 3 new shaders, 2 new pipelines",
            "[log] [webgpu] per frame: 56 draws, 0 GS draws, CB ring 120 KB (10 hits, 2 unchanged, 0 shared, 0 copies), 0 per-draw CB groups, res groups 900 memo / 20 cached / 0 hashed / 1 new, 300 live",
            "[log] [fps] 600 frames: 48.8 fps",
            "[log] [files] cache 420 MB of 682 MB; 512 MB downloaded, 37 MB refetched",
            "[log] [frame] first present at 12.34 s",
            "[log] [mem] game memory 3800 MB in use, 6568 MB at most, of 7168 MB; wasm memory 7504 MB",
        ]);
        let m = Metrics::from_console(&c);
        assert_eq!(m.mem_used_mb, Some(4030));
        assert_eq!(m.mem_peak_mb, Some(6568));
        assert_eq!(m.wasm_mb, Some(7504));
        assert_eq!(m.runtime_heap_mb, Some(336));
        assert_eq!(m.shaders, Some(16766));
        assert_eq!(m.hitches, Some(2));
        assert_eq!(m.draws_max, Some(56));
        assert_eq!(m.first_present_s, Some(12.34));
        assert_eq!(m.game_fps, Some(48.8));
        assert_eq!((m.cache_mb, m.cache_max_mb, m.downloaded_mb, m.refetched_mb), (Some(420), Some(682), Some(512), Some(37)));
    }

    #[test]
    fn compare_says_which_way_a_change_went() {
        let base = json!({"fps_avg": 40.0, "mem_peak_mb": 6000.0, "first_present_s": 20.0, "hitches": 10});
        let better = json!({"fps_avg": 50.0, "mem_peak_mb": 5000.0, "first_present_s": 15.0, "hitches": 2});
        assert_eq!(compare(&base, &better).matches("better").count(), 4, "{}", compare(&base, &better));
        let worse = json!({"fps_avg": 30.0, "mem_peak_mb": 7000.0, "first_present_s": 25.0, "hitches": 20});
        assert_eq!(compare(&base, &worse).matches("WORSE").count(), 4);
    }

    #[test]
    fn compare_skips_unmeasured_and_flags_a_failed_run() {
        let base = json!({"fps_avg": 40.0, "mem_peak_mb": 6000.0, "passed": true, "page_errors": [], "stalled_seconds": 0.0, "screen_variance": 30.0});
        let new = json!({"fps_avg": 41.0, "mem_peak_mb": null, "passed": false, "page_errors": ["RangeError: x"], "stalled_seconds": 0.0, "screen_variance": 30.0});
        let c = compare(&base, &new);
        assert!(!c.contains("peak game memory"), "an absent metric must not read as a drop: {c}");
        assert!(c.contains("FAILED"), "{c}");
        assert!(c.contains("new page error"), "{c}");
        assert!(!c.contains("better"), "a failed run must not report improvements: {c}");
    }
}

pub fn summary(r: &Value) -> String {
    let ctx = r["contexts"].as_array().filter(|a| !a.is_empty()).map(|a| a.iter().filter_map(|x| x.as_str()).collect::<Vec<_>>().join(", ")).unwrap_or("none".into());
    let mut lines = vec![format!("Headless test: {}", if r["passed"].as_bool() == Some(true) { "PASS" } else { "FAIL" }),
        format!("  graphics contexts: {ctx}"), format!("  frame rate (browser rAF): {}", r["fps_avg"]),
        format!("  screen variance: {} (near 0 means a blank screen)", r["screen_variance"])];
    if r["mem_peak_mb"].as_u64().unwrap_or(0) > 0 {
        lines.push(format!("  memory: {} MB peak, {} MB wasm heap, {} MB runtime ({} shaders)", r["mem_peak_mb"], r["wasm_mb"], r["runtime_heap_mb"], r["shaders"]));
    }
    if let Some(t) = r["first_present_s"].as_f64() {
        lines.push(format!("  first frame presented: {t:.2} s"));
    }
    if r["hitches"].as_u64().unwrap_or(0) > 0 {
        lines.push(format!("  hitches logged: {} (shader/pipeline compiles or downloads)", r["hitches"]));
    }
    if let Some(f) = r["game_fps"].as_f64() {
        lines.push(format!("  game frame rate: {f:.1} fps (runtime, last 600 frames)"));
    }
    if r["downloaded_mb"].as_u64().unwrap_or(0) > 0 {
        lines.push(format!("  files: {} MB downloaded, {} MB re-downloaded after eviction, cache {} of {} MB",
                           r["downloaded_mb"], r["refetched_mb"], r["cache_mb"], r["cache_max_mb"]));
    }
    if r["draws_max"].as_u64().unwrap_or(0) > 0 {
        lines.push(format!("  draws in a frame: {} (busiest)", r["draws_max"]));
    }
    if r["package_mb"].as_f64().unwrap_or(0.0) > 0.0 {
        lines.push(format!("  package: {} MB (module {} MB)", r["package_mb"], r["module_mb"]));
    }
    if r["stalled_seconds"].as_f64().unwrap_or(0.0) > 0.0 {
        lines.push(format!("  page unresponsive: {} s", r["stalled_seconds"]));
    }
    let cut = |s: &str| s.chars().take(300).collect::<String>();
    if let Some(f) = r["fatal"].as_str() {
        lines.push(format!("  fatal: {}", cut(f)));
    }
    for e in r["page_errors"].as_array().into_iter().flatten().take(5) {
        lines.push(format!("  page error: {}", cut(e.as_str().unwrap_or(""))));
    }
    for f in r["failed_requests"].as_array().into_iter().flatten().take(5) {
        lines.push(format!("  failed request: {}", cut(f.as_str().unwrap_or(""))));
    }
    lines.join("\n")
}
