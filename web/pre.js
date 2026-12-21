// SIMH in a web browser (web/README.md): set up the file system before main().
//
// The page gives:
//   Module.simhFiles   {path: Uint8Array}  small files (vax.ini, boot code)
//   Module.simhDisks   [{path, size, chunk, chunks}]  sparse disks: chunks is a
//                      Map from chunk number to a Uint8Array of chunk bytes;
//                      a chunk not in the map reads as zeros
//   Module.simhStdout  function(byte)  SIMH's own messages (stdout, stderr)
// A sparse disk keeps only the chunks that hold data, so a 456 MB RA81 with
// 40 MB on it takes 40 MB of memory.  Writes stay in the page.

Module['preRun'] = Module['preRun'] || [];
Module['preRun'].push(function () {
  var out = Module['simhStdout'] || null;
  FS.init(function () { return null; }, out, out);
  var files = Module['simhFiles'] || {};
  Object.keys(files).forEach(function (path) {
    var dir = path.substring(0, path.lastIndexOf('/'));
    if (dir) FS.mkdirTree(dir);
    FS.writeFile(path, files[path]);
  });
  (Module['simhDisks'] || []).forEach(simhSparseDisk);
});

function simhSparseDisk(d) {
  var CH = d.chunk, map = d.chunks;
  var slash = d.path.lastIndexOf('/');
  var dir = d.path.substring(0, slash) || '/', name = d.path.substring(slash + 1);
  FS.mkdirTree(dir);
  var node = FS.createNode(FS.lookupPath(dir).node, name, 0x81B6 /* regular file, 0666 */, 0);
  node.node_ops = {
    getattr: function (n) {
      var t = new Date(0);
      return { dev: 1, ino: n.id, mode: n.mode, nlink: 1, uid: 0, gid: 0, rdev: 0,
               size: d.size, atime: t, mtime: t, ctime: t, blksize: 4096,
               blocks: Math.ceil(d.size / 512) };
    },
    setattr: function (n, attr) {
      if (attr.size !== undefined) d.size = attr.size;
    }
  };
  node.stream_ops = {
    llseek: function (s, off, whence) {
      var p = off;
      if (whence === 1) p += s.position;
      else if (whence === 2) p += d.size;
      if (p < 0) throw new FS.ErrnoError(28);
      return p;
    },
    read: function (s, buf, off, len, pos) {
      if (pos >= d.size) return 0;
      len = Math.min(len, d.size - pos);
      var dst = new Uint8Array(buf.buffer, buf.byteOffset + off, len), done = 0;
      while (done < len) {
        var p = pos + done, ci = Math.floor(p / CH), co = p - ci * CH;
        var n = Math.min(CH - co, len - done), c = map.get(ci);
        if (c) dst.set(c.subarray(co, co + n), done);
        else dst.fill(0, done, done + n);
        done += n;
      }
      return len;
    },
    write: function (s, buf, off, len, pos) {
      var src = new Uint8Array(buf.buffer, buf.byteOffset + off, len), done = 0;
      while (done < len) {
        var p = pos + done, ci = Math.floor(p / CH), co = p - ci * CH;
        var n = Math.min(CH - co, len - done), part = src.subarray(done, done + n);
        var c = map.get(ci);
        if (!c) {
          var zero = true;
          for (var i = 0; i < n; i++) if (part[i]) { zero = false; break; }
          if (zero) { done += n; continue; }  // zeros on a zero chunk
          c = new Uint8Array(CH);
          map.set(ci, c);
        }
        c.set(part, co);
        done += n;
      }
      if (pos + len > d.size) d.size = pos + len;
      return len;
    }
  };
}
