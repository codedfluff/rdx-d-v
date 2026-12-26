"""The server net.html asks (from another origin): CORS cases, methods,
headers, cookies, slow replies. Used by tools/smoke.py; on its own:
python tools/webtests/netsrv.py [port]  (net.html?port)"""
import http.server
import time


class NetHandler(http.server.BaseHTTPRequestHandler):
    protocol_version="HTTP/1.1"
    def log_message(s,*a): pass
    def out(s,code,body,h={}):
        b=body if isinstance(body,bytes) else body.encode()
        s.send_response(code)
        for k,v in h.items(): s.send_header(k,v)
        s.send_header("Content-Length",str(len(b))); s.end_headers()
        if s.command!="HEAD": s.wfile.write(b)
    counts={}
    def go(s):
        n=int(s.headers.get("Content-Length") or 0); body=s.rfile.read(n); p=s.path.split("?")[0]; o=s.headers.get("Origin") or ""
        A={"Access-Control-Allow-Origin":o or "*"}
        if s.command=="OPTIONS":
            if p=="/nopre": return s.out(403,"")
            return s.out(204,"",{**A,"Access-Control-Allow-Methods":"PUT","Access-Control-Allow-Headers":"x-a, content-type","Access-Control-Max-Age":"60"})
        if p.startswith("/kept/"): # /kept/KIND?key: how often it was asked for; /kept/asked?key: that, and how many were "still right?"
            kind=p[6:]; c=NetHandler.counts.setdefault(s.path.split("?")[-1],[0,0])
            if kind=="asked": return s.out(200,"%d,%d"%tuple(c),{**A,"Cache-Control":"no-store"})
            c[0]+=1
            if s.headers.get("If-None-Match")=='"e1"' and kind=="tag": c[1]+=1; return s.out(304,"",{**A,"ETag":'"e1"'})
            how={"long":{"Cache-Control":"max-age=600"},"never":{"Cache-Control":"no-store, max-age=600"},"tag":{"Cache-Control":"no-cache","ETag":'"e1"'},
                 "soon":{"Cache-Control":"max-age=1"},"vary":{"Cache-Control":"max-age=600","Vary":"X-Odd"},"cookie":{"Cache-Control":"max-age=600","Vary":"Cookie, Accept-Encoding"},"plain":{}}
            return s.out(200,str(c[0]),{**A,**how[kind]})
        if p=="/closed": return s.out(200,"secret")
        if p=="/open" or p=="/nopre": return s.out(200,"open",{**A,"X-Hidden":"1","X-Shown":"2","Access-Control-Expose-Headers":"X-Shown"})
        if p=="/cookie": return s.out(200,"cookie="+(s.headers.get("Cookie") or ""),{**A,"Access-Control-Allow-Credentials":"true","Set-Cookie":"k=v; Path=/"})
        if p=="/echo": return s.out(200,s.command+"|"+(s.headers.get("Content-Type") or "")+"|"+(s.headers.get("X-A") or "")+"|"+body.decode("latin1"),A)
        if p=="/bytes": return s.out(200,bytes(range(256)),{**A,"Content-Type":"application/octet-stream"})
        if p=="/slow": time.sleep(0.5); return s.out(200,"slow",A)
        if p=="/slow.js": time.sleep(0.4); return s.out(200,"L.push('slow.js')")
        if p=="/fast.js": return s.out(200,"L.push('fast.js')")
        s.out(404,"no",A)
    do_GET=do_POST=do_PUT=do_HEAD=do_OPTIONS=do_DELETE=go


if __name__ == "__main__":
    import sys
    http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1]) if len(sys.argv) > 1 else 8767), NetHandler).serve_forever()
