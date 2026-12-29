/* Mock of the ZV-E10 plugin HTTP server (src/zvp_share_http.c + src/zvp_share.c).
 * Field names and query parameters mirror the C JSON builders so the browser tests
 * exercise the same contract the camera serves. */
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';

const MIME = { '.jpg': 'image/jpeg', '.JPG': 'image/jpeg', '.mp4': 'video/mp4', '.arw': 'application/octet-stream' };

const PASS_FIELDS = ['ap_pass', 'sta_pass', 'ftp_pass'];

export function startMock({ pageHtml, fixturesDir, port = 0 }) {
  const media = JSON.parse(fs.readFileSync(path.join(fixturesDir, 'media.json'), 'utf8')).items;
  const byPath = new Map(media.map((it) => [it.path, it]));
  const stats = { scans: 0, pushes: [], applyWifi: 0, configPosts: [] };
  let config = {
    wifi_mode: 0, ap_channel: 149, http_port: 8080, http_pin: '',
    ftp_enabled: 0, ftp_auto_push: 0, ftp_include_raw: 0,
    ap_ssid: 'ZVE10-AP', ap_pass: 'zvp12345', sta_ssid: '', sta_pass: '',
    ftp_url: '', ftp_user: '', ftp_pass: '', ftp_remote_dir: '/DCIM',
  };

  const pub = (it) => ({
    path: it.path, name: it.name, folder: it.folder, kind: it.kind,
    size: it.size, date: it.date, time: it.time,
  });

  function sendJson(res, obj, code = 200) {
    const b = Buffer.from(JSON.stringify(obj), 'utf8');
    res.writeHead(code, { 'Content-Type': 'application/json; charset=utf-8', 'Content-Length': b.length, 'Cache-Control': 'no-store' });
    res.end(b);
  }
  function sendFile(res, file, name, asDownload) {
    let body;
    try { body = fs.readFileSync(file); } catch { res.writeHead(404); res.end(); return; }
    const h = {
      'Content-Type': MIME[path.extname(file)] || 'application/octet-stream',
      'Content-Length': body.length,
    };
    if (asDownload) h['Content-Disposition'] = 'attachment; filename="' + name + '"';
    res.writeHead(200, h);
    res.end(body);
  }
  function readBody(req) {
    return new Promise((resolve) => {
      let s = '';
      req.on('data', (c) => { s += c; });
      req.on('end', () => resolve(s));
    });
  }

  const server = http.createServer(async (req, res) => {
    const u = new URL(req.url, 'http://127.0.0.1');
    const q = u.searchParams;
    const p = u.pathname;

    if (p === '/' || p === '/index.html') {
      const b = Buffer.from(pageHtml, 'utf8');
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Content-Length': b.length, 'Cache-Control': 'no-store' });
      return res.end(b);
    }

    if (p === '/api/status') {
      return sendJson(res, {
        state: 2, wifi_mode: config.wifi_mode, channel: config.ap_channel, http_port: 8080,
        http_running: true, http_kbps: 1240, http_active: 1, http_bytes: 998877,
        media_total: media.length,
        media_jpg: media.filter((i) => i.kind === 'jpg').length,
        media_arw: media.filter((i) => i.kind === 'arw').length,
        media_mp4: media.filter((i) => i.kind === 'mp4').length,
        ftp_enabled: config.ftp_enabled, ftp_auto: config.ftp_auto_push, ftp_kbps: 0,
        ip: '192.168.122.1', ssid: config.ap_ssid, status: 'ready',
      });
    }

    if (p === '/api/media') {
      const type = q.get('type') || 'all';
      const date = q.get('date') || '';
      const off = parseInt(q.get('offset') || '0', 10);
      const lim = parseInt(q.get('limit') || '48', 10);
      let sel = media.slice();
      if (type !== 'all') sel = sel.filter((i) => i.kind === type);
      if (date) sel = sel.filter((i) => i.date === date);
      const dates = [];
      for (const i of media) if (!dates.includes(i.date)) dates.push(i.date);
      return sendJson(res, {
        total: media.length,
        jpg: media.filter((i) => i.kind === 'jpg').length,
        arw: media.filter((i) => i.kind === 'arw').length,
        mp4: media.filter((i) => i.kind === 'mp4').length,
        filtered: sel.length,
        dates,
        items: sel.slice(off, off + lim).map(pub),
      });
    }

    if (p === '/api/thumb') {
      const it = byPath.get(q.get('path') || '');
      if (!it) { res.writeHead(404); return res.end(); }
      return sendFile(res, q.get('preview') === '1' && it.kind === 'jpg' ? it._file : it._thumb, it.name, false);
    }

    if (p === '/api/file') {
      const it = byPath.get(q.get('path') || '');
      if (!it) { res.writeHead(404); return res.end(); }
      return sendFile(res, it._file, it.name, q.get('dl') === '1');
    }

    if (p === '/api/fs') {
      const want = q.get('path') || 'A:/';
      if (want === 'A:/') {
        return sendJson(res, {
          ok: true, path: 'A:/', parent: '', drives: ['A:/'],
          items: [
            { name: 'DCIM', path: 'A:/DCIM', is_dir: 1, size: 0, kind: 'dir' },
            { name: 'ZVP_README.TXT', path: 'A:/ZVP_README.TXT', is_dir: 0, size: 311, kind: 'file' },
          ],
        });
      }
      if (want === 'A:/DCIM') {
        return sendJson(res, {
          ok: true, path: 'A:/DCIM', parent: 'A:/', drives: ['A:/'],
          items: [{ name: '100MSDCF', path: 'A:/DCIM/100MSDCF', is_dir: 1, size: 0, kind: 'dir' }],
        });
      }
      if (want === 'A:/DCIM/100MSDCF') {
        return sendJson(res, {
          ok: true, path: want, parent: 'A:/DCIM', drives: ['A:/'],
          items: media.map((i) => ({ name: i.name, path: i.path, is_dir: 0, size: i.size, kind: i.kind })),
        });
      }
      return sendJson(res, { ok: false, err: 'list failed (-2)', path: want }, 404);
    }

    if (p === '/api/scan' && req.method === 'POST') {
      stats.scans++;
      return sendJson(res, { ok: true, total: media.length, mp4: media.filter((i) => i.kind === 'mp4').length });
    }

    if (p === '/api/config' && req.method === 'GET') {
      // Mirror the camera since #188: the passwords never leave the body, only
      // a flag saying one is stored.
      const safe = {};
      for (const [k, v] of Object.entries(config)) {
        if (PASS_FIELDS.includes(k)) safe[k + '_set'] = v ? 1 : 0;
        else safe[k] = v;
      }
      return sendJson(res, safe);
    }
    if (p === '/api/config' && req.method === 'POST') {
      const body = await readBody(req);
      let obj = {};
      try { obj = JSON.parse(body); } catch { return sendJson(res, { ok: false }, 400); }
      stats.configPosts.push(obj);
      // An absent password field means "leave it alone"; *_pass_clear empties it.
      for (const k of PASS_FIELDS) {
        if (obj[k + '_clear']) { obj[k] = ''; }
        else if (!(k in obj)) { delete obj[k]; }
        delete obj[k + '_clear'];
      }
      config = Object.assign({}, config, obj);
      return sendJson(res, { ok: true });
    }
    if (p === '/api/apply_wifi' && req.method === 'POST') { stats.applyWifi++; return sendJson(res, { ok: true }); }
    if (p === '/api/myip') return sendJson(res, { ok: true, ip: '192.168.122.57' });
    if (p === '/api/ftp_status') {
      return sendJson(res, {
        enabled: config.ftp_enabled, auto_push: config.ftp_auto_push, include_raw: config.ftp_include_raw,
        wifi_ready: 1, uploading: false, queued: stats.pushes.flat().length, sent_ok: 0, sent_fail: 0,
        kbps: 0, pct: 0, cur_file: '', status: 'idle', ftp_url: config.ftp_url,
      });
    }
    if (p === '/api/ftp_push' && req.method === 'POST') {
      const body = await readBody(req);
      let obj = {};
      try { obj = JSON.parse(body || '{}'); } catch { obj = {}; }
      if (!config.ftp_url) return sendJson(res, { ok: false, err: 'ftp url not set' });
      const paths = obj.paths || media.map((i) => i.path);
      stats.pushes.push(paths);
      return sendJson(res, { ok: true, queued: paths.length });
    }

    res.writeHead(404, { 'Content-Type': 'text/plain' });
    res.end('not found');
  });

  return new Promise((resolve) => {
    server.listen(port, '127.0.0.1', () => {
      resolve({ server, port: server.address().port, stats, media, setConfig: (c) => { config = Object.assign(config, c); } });
    });
  });
}
