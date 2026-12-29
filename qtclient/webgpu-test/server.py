import http.server,os,sys
root,out,port=sys.argv[1],sys.argv[2],int(sys.argv[3]); os.makedirs(out,exist_ok=True); os.chdir(root)
class H(http.server.SimpleHTTPRequestHandler):
    def end_headers(s):
        s.send_header('Cross-Origin-Opener-Policy','same-origin'); s.send_header('Cross-Origin-Embedder-Policy','require-corp'); s.send_header('Cache-Control','no-store'); super().end_headers()
    def do_POST(s):
        if s.path.endswith('undefined') or not s.path.startswith('/save/'): s.send_error(404); return
        d=s.rfile.read(int(s.headers['Content-Length'])); open(os.path.join(out,os.path.basename(s.path)),'wb').write(d); s.send_response(200); s.end_headers()
    def log_message(s,*a): pass
http.server.ThreadingHTTPServer(('127.0.0.1',port),H).serve_forever()
