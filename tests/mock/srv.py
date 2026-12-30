import http.server,json
class H(http.server.BaseHTTPRequestHandler):
    def log_message(s,*a): pass
    def do_GET(s):
        lock=s.headers.get('Authorization')=='Bearer lock'
        ok=(lock or s.headers.get('Authorization')=='Bearer good.tok-1') and s.path=='/api/oauth/account'
        b=json.dumps({"subscription":{"plan":"Plus","monthly_credits":22,"credits_remaining":15.5,"rollover_credits":2,"current_period_end":"2027-01-14T00:00:00.000Z"},"paid_service_access":{"purchased_credits_remaining":5},"usage_window":{"gauges":[{"id":"day","scope":"all","label":"Today","used_bp":2550,"resets_at_ms":1798300000000},{"id":"week","scope":"all","label":"This week","used_bp":5000,"resets_at_ms":1798900000000},{"id":"month","scope":"all","label":"This month","used_bp":10000,"resets_at_ms":1799900000000},{"id":"top_tier","scope":"top_tier","label":"Large models (monthly)","used_bp":1200,"resets_at_ms":1799900000000}]}} if ok and not lock else {"subscription":{"plan":"P"},"paid_service_access":{"organisation_id":"GEHEIM","paid_access":False,"reason":"no_usable_credits","purchased_credits_remaining":0},"usage_window":{"paused_reason":"payment_past_due","gauges":[]}} if lock else {"error":"x"}).encode()
        s.send_response(200 if ok else 401);s.end_headers();s.wfile.write(b)
http.server.HTTPServer(('127.0.0.1',18765),H).serve_forever()
