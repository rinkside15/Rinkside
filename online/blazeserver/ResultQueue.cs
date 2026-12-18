#nullable enable
using System.Text.Json;
using System.Threading;

namespace Zamboni3;

// The result posts to the match server (ResultForwarder). Each carries an Idempotency-Key (its
// match UUID): the match server answers a repeat with its first answer and counts it once, so a
// post is sent again until the match server answers it, waiting longer each time. A waiting
// post is kept in the folder, one file each, and sent again after a restart. Without retries a
// post is sent once, as it used to be.
public sealed class ResultQueue
{
    private readonly HttpClient _http;
    private readonly string _url, _serverKey;
    private readonly bool _retry;
    private readonly string _folder;  // empty: waiting posts are kept in memory only
    private readonly Action<string> _info, _warn;
    public TimeSpan FirstDelay = TimeSpan.FromSeconds(2);
    public TimeSpan MaxDelay = TimeSpan.FromMinutes(5);

    public record Entry(string Path, string Key, string Body);

    // Posts not yet answered, in every queue: a draining server waits for them (Slots).
    private static int _waiting;
    public static int Waiting => Volatile.Read(ref _waiting);

    public ResultQueue(HttpClient http, string url, string serverKey, bool retry, string folder,
                       Action<string> info, Action<string> warn)
    {
        (_http, _url, _serverKey, _retry, _folder, _info, _warn) = (http, url, serverKey, retry, folder, info, warn);
    }

    public Task Post(string path, string key, string body)
    {
        var entry = new Entry(path, key, body);
        string? file = null;
        if (_retry && _folder != "")
        {
            try
            {
                Directory.CreateDirectory(_folder);
                file = System.IO.Path.Combine(_folder, FileName(entry));
                File.WriteAllText(file + ".tmp", JsonSerializer.Serialize(entry));
                File.Move(file + ".tmp", file, true);
            }
            catch (Exception e)
            {
                _warn($"result not queued on disk: {e.Message}");
                file = null;
            }
        }
        return Deliver(entry, file);
    }

    // The posts an earlier run left waiting.
    public void Resume()
    {
        if (!_retry || _folder == "" || !Directory.Exists(_folder)) return;
        foreach (var file in Directory.GetFiles(_folder, "*.json"))
        {
            try
            {
                var entry = JsonSerializer.Deserialize<Entry>(File.ReadAllText(file));
                // A file without its path, key or body can never be sent: retried, it was tried
                // forever. Set aside (not *.json, so not resumed again) for a look.
                if (entry is not { Path: not null, Key: not null, Body: not null })
                {
                    _warn($"queued result {System.IO.Path.GetFileName(file)} incomplete; set aside as .bad");
                    File.Move(file, file + ".bad", true);
                    continue;
                }
                _ = Deliver(entry, file);
            }
            catch (Exception e)
            {
                _warn($"queued result {System.IO.Path.GetFileName(file)} unreadable: {e.Message}");
            }
        }
    }

    private async Task Deliver(Entry entry, string? file)
    {
        Interlocked.Increment(ref _waiting);
        try
        {
            var delay = FirstDelay;
            while (!await SendOnce(entry) && _retry)
            {
                _warn($"result retried in {delay.TotalSeconds:0} s");
                await Task.Delay(delay);
                delay = delay * 2 < MaxDelay ? delay * 2 : MaxDelay;
            }
        }
        finally
        {
            Interlocked.Decrement(ref _waiting);
        }
        if (file == null) return;
        try { File.Delete(file); }
        catch (Exception e) { _warn($"queued result not removed: {e.Message}"); }
    }

    // Done: the match server answered (a refusal too: sending it again changes nothing).
    private async Task<bool> SendOnce(Entry entry)
    {
        try
        {
            // A plain body with its length: JsonContent streams it chunked, which the match
            // server (Python's http.server) reads as empty ("unknown mode").
            using var message = new HttpRequestMessage(HttpMethod.Post, _url.TrimEnd('/') + entry.Path)
            {
                Content = new StringContent(entry.Body, System.Text.Encoding.UTF8, "application/json")
            };
            message.Headers.Add("X-Server-Key", _serverKey);
            message.Headers.Add("Idempotency-Key", entry.Key);
            using var response = await _http.SendAsync(message);
            var code = (int)response.StatusCode;
            _info($"result {entry.Path} {entry.Key} -> {code}");  // not the body: it names players
            return code < 500 && code != 408 && code != 429;
        }
        catch (Exception e)
        {
            _warn($"result not sent to the match server: {e.Message}");
            return false;
        }
    }

    private static string FileName(Entry entry) =>
        new string((entry.Path.TrimStart('/').Replace('/', '-') + "-" + entry.Key)
            .Select(c => char.IsAsciiLetterOrDigit(c) || c == '-' ? c : '_').ToArray()) + ".json";
}
