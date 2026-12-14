import std.core;
import std.env;
import std.fs;
import std.io;
import std.json;
import std.http;
import std.tls;
import std.quic;
import std.net;
import std.sync;

struct Metrics {
    requests: u64;
    bytes_in: u64;
    bytes_out: u64;
}

fun handle_compute(req: *http.Request, metrics: *sync.Mutex![Metrics], log_mu: *sync.Mutex![fs.File]) -> http.Response {
    // Per-request region: entire request JSON DOM + intermediate strings drop in O(1)
    region [131_072] {
        const body_bytes = req.body.read_all().unwrap_or(&[]);
        const doc = json.parse(str.from_utf8_lossy(body_bytes));

        var n: i64 = 128;
        if const Result.Ok(json.JsonValue.Object(obj)) = doc {
            n = obj.get("n").and_then(fun(v: *json.JsonValue) -> Option![i64] { return v.as_i64(); }).unwrap_or(128);
        }

        // Arbitrary-precision Fibonacci/power compute
        var a: bigint = 0;
        var b: bigint = 1;
        for var i: i64; i < n; i += 1 {
            const next = a + b;
            a = b;
            b = next;
        }

        const out_json = f"{{\"ok\":true,\"n\":{n},\"fib_mod\":{b % 1_000_000_007}}}";
        {
            var m = metrics.lock();
            m.get_mut().requests += 1;
            m.get_mut().bytes_in += body_bytes.len() as u64;
            m.get_mut().bytes_out += out_json.len() as u64;
        }
        {
            var lf = log_mu.lock();
            _ = lf.get_mut().write(f"{n}\n".as_bytes());
        }

        var hdrs = http.Headers();
        hdrs.set("content-type", "application/json");
        return http.Response.with_body(http.Status.Ok, hdrs, out_json.as_bytes());
    }
}

fun main() -> Result![(), io.IoError] {
    const args = env.args();
    const proto = if args.len() > 1 { yield args[1]; } else { yield "h2c"; };
    const total_reqs = if args.len() > 2 { yield i64.parse(args[2]).unwrap_or(500); } else { yield 500; };
    const workers = if args.len() > 3 { yield i64.parse(args[3]).unwrap_or(16); } else { yield 16; };

    const log_path = "/tmp/slang_service_audit.log";
    var log_file = fs.File.create(log_path)?;
    log_file.set_permissions(fs.Permissions(0o600))?;

    var metrics = sync.Arc(sync.Mutex(Metrics.{}));
    var log_mu = sync.Arc(sync.Mutex(move log_file));
    var stop_ch: Chan![bool] = Chan![bool](1);

    const h2c_addr = net.SocketAddr.parse("127.0.0.1:18080")?;
    const h3_addr = net.SocketAddr.parse("127.0.0.1:18443")?;
    const tls_cfg = tls.TlsConfig.self_signed_ephemeral(&["h2", "h3"]);

    const handler = fun[metrics, log_mu](req: *http.Request) -> http.Response {
        return handle_compute(req, metrics.get(), log_mu.get());
    };

    if proto == "h3" {
        cor fun[h3_addr, tls_cfg, handler, stop_ch]() {
            _ = http.Server.listen_h3(h3_addr, quic.QuicConfig(tls_cfg), handler, stop_ch);
        }();
    } else {
        cor fun[h2c_addr, handler, stop_ch]() {
            _ = http.Server.listen_h2c(h2c_addr, handler, stop_ch);
        }();
    }

    var wg = sync.WaitGroup();
    const per_worker = total_reqs / workers;
    const url = if proto == "h3" { yield "https://127.0.0.1:18443/compute"; } else { yield "http://127.0.0.1:18080/compute"; };
    const ver = if proto == "h3" { yield http.Version.Http3; } else { yield http.Version.Http2; };

    for var w: i64; w < workers; w += 1 {
        wg.add(1);
        cor fun[w, per_worker, url, ver, tls_cfg, wg]() {
            var client = http.Client(tls_cfg);
            for var i: i64; i < per_worker; i += 1 {
                const payload = f"{{\"n\":{64 + (w + i) % 64}}}";
                var hdrs = http.Headers();
                hdrs.set("content-type", "application/json");
                _ = client.request(http.Request.post(url, hdrs, payload.as_bytes()), ver);
            }
            wg.done();
        }();
    }

    wg.wait();
    stop_ch <- true;
    fs.remove(log_path)?;

    const snap = metrics.get().lock();
    println(f"bench_service proto={proto} reqs={snap.get().requests} in={snap.get().bytes_in} out={snap.get().bytes_out}");
    return Result.Ok(());
}
