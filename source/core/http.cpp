// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — HTTP(S) for the sources, through libcurl

#include "core/http.hpp"

#include "core/config.hpp"
#include "core/files.hpp"

#include <cctype>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <unistd.h>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <curl/curl.h>

namespace relay::http
{

namespace
{

const char* USER_AGENT = "RelayNX/1.0 (Nintendo Switch)";

/// libcurl wants the shared handle locked around every use of shared state:
/// two pieces of one download fetch in parallel, so the jar is touched from
/// more than one thread
std::mutex& shareMutex(curl_lock_data data)
{
    static std::mutex locks[CURL_LOCK_DATA_LAST];
    return locks[data];
}

void shareLock(CURL*, curl_lock_data data, curl_lock_access, void*)
{
    shareMutex(data).lock();
}

void shareUnlock(CURL*, curl_lock_data data, void*)
{
    shareMutex(data).unlock();
}

/// The cookie jar every request shares: a source whose link is a login answers
/// with a session, and the listing that follows must carry it.
CURLSH* jar()
{
    static CURLSH* shared = nullptr;
    if (shared)
        return shared;
    shared = curl_share_init();
    if (shared)
    {
        curl_share_setopt(shared, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
        curl_share_setopt(shared, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(shared, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
        curl_share_setopt(shared, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        curl_share_setopt(shared, CURLSHOPT_LOCKFUNC, &shareLock);
        curl_share_setopt(shared, CURLSHOPT_UNLOCKFUNC, &shareUnlock);
    }
    return shared;
}

void startCurl()
{
    static bool started = false;
    if (started)
        return;
    started = true;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    (void)jar();
}

/// What every request of the app sets: the jar, and the cookie engine on.
void useJar(CURL* curl)
{
    if (CURLSH* shared = jar())
        curl_easy_setopt(curl, CURLOPT_SHARE, shared);
    curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
}

struct Sink
{
    std::string* text = nullptr;
    FILE* file        = nullptr;
    std::atomic<bool>* cancel = nullptr;
    size_t limit      = 0; ///< stop after this many bytes, 0 for no limit
};

size_t writeString(char* data, size_t size, size_t count, void* user)
{
    auto* sink = static_cast<Sink*>(user);
    if (sink->cancel && sink->cancel->load())
        return 0; // libcurl reads a short write as the end of the transfer
    if (sink->limit && sink->text->size() + size * count > sink->limit)
        return 0; // a host that ignores Range must not pour a whole package here
    sink->text->append(data, size * count);
    return size * count;
}

size_t writeFile(char* data, size_t size, size_t count, void* user)
{
    auto* sink = static_cast<Sink*>(user);
    if (sink->cancel && sink->cancel->load())
        return 0;
    // The first bytes are kept: a refusal is a short body worth quoting
    if (sink->text && sink->text->size() < 200)
    {
        sink->text->append(data, size * count > 200 ? 200 - sink->text->size() : size * count);
        if (sink->text->size() >= 200)
            sink->text->resize(200);
    }
    return std::fwrite(data, size, count, sink->file) * size;
}

/// Reads the response headers, keeping the redirect target.
size_t readLocation(char* data, size_t size, size_t count, void* user)
{
    auto* location = static_cast<std::string*>(user);
    std::string line(data, size * count);

    std::string lower;
    for (char c : line)
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.compare(0, 10, "location: ") != 0)
        return size * count;

    std::string value = line.substr(10);
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' '))
        value.pop_back();
    *location = value;
    return size * count;
}

struct Transfer
{
    const std::function<void(const Progress&)>* progress = nullptr;
    std::atomic<bool>* cancel                           = nullptr;
    Progress state;
    uint64_t lastDone   = 0; ///< at the last sample
    uint64_t lastMicros = 0; ///< when it was taken
};

/// Monotonic microseconds, for a rate measured over a real interval
uint64_t micros()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000ull + static_cast<uint64_t>(now.tv_nsec) / 1000ull;
}

int onProgress(void* user, curl_off_t totalDownload, curl_off_t done, curl_off_t, curl_off_t)
{
    auto* transfer = static_cast<Transfer*>(user);
    transfer->state.done  = static_cast<uint64_t>(done);
    transfer->state.total = static_cast<uint64_t>(totalDownload);

    // Between a quarter and a second apart: often enough to move, rare enough
    // that the measurement is not noise
    const uint64_t now = micros();
    if (transfer->lastMicros == 0)
    {
        transfer->lastMicros = now;
        transfer->lastDone   = transfer->state.done;
    }
    else if (now - transfer->lastMicros >= 250000)
    {
        const double seconds = static_cast<double>(now - transfer->lastMicros) / 1000000.0;
        transfer->state.rate = static_cast<double>(transfer->state.done - transfer->lastDone) / seconds;
        transfer->lastDone   = transfer->state.done;
        transfer->lastMicros = now;
    }

    if (transfer->progress && *transfer->progress)
        (*transfer->progress)(transfer->state);

    if (transfer->cancel && transfer->cancel->load())
        return 1; // aborts the transfer
    return 0;
}

#ifdef __SWITCH__
#include <switch.h>
#endif

#ifdef __SWITCH__
// The console has no CA store on disk: switch-curl keeps the bundle in romfs
// when the app ships one, and the system's own root is not reachable from
// homebrew. https is kept working with the bundle when it is there.
void applyTls(CURL* curl)
{
    if (relay::files::exists("romfs:/cacert.pem"))
    {
        curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/cacert.pem");
        return;
    }
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
}
#else
void applyTls(CURL*) {}
#endif

} // namespace

std::string version()
{
    return curl_version_info(CURLVERSION_NOW)->version;
}

namespace
{

/// Reads the response headers, keeping the cookies a sign-in sets.
size_t readHeaders(char* data, size_t size, size_t count, void* user)
{
    auto* cookies = static_cast<std::vector<std::string>*>(user);
    std::string line(data, size * count);

    std::string lower;
    for (char c : line)
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.compare(0, 11, "set-cookie:") != 0)
        return size * count;

    std::string value = line.substr(11);
    size_t semicolon  = value.find(';');
    if (semicolon != std::string::npos)
        value.resize(semicolon);
    while (!value.empty() && (value.front() == ' ' || value.back() == ' ' || value.back() == '\r' ||
                              value.back() == '\n'))
    {
        if (value.front() == ' ')
            value.erase(value.begin());
        else
            value.pop_back();
    }
    if (!value.empty())
        cookies->push_back(value);
    return size * count;
}

} // namespace

Response postForm(const std::string& url, const std::string& body, const std::vector<std::string>& headers,
    long timeoutSeconds)
{
    startCurl();

    Response response;
    CURL* curl = curl_easy_init();
    if (!curl)
    {
        response.error = "libcurl would not start";
        return response;
    }

    Sink sink;
    sink.text = &response.body;

    struct curl_slist* list = nullptr;
    list = curl_slist_append(list, "Content-Type: application/x-www-form-urlencoded");
    for (const std::string& header : headers)
        list = curl_slist_append(list, header.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &writeString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readHeaders);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response.setCookies);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSeconds);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
    useJar(curl);
    applyTls(curl);

    CURLcode result = curl_easy_perform(curl);
    if (result != CURLE_OK)
        response.error = curl_easy_strerror(result);
    else
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);

    char* effective = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective)
        response.url = effective;

    curl_slist_free_all(list);
    curl_easy_cleanup(curl);
    return response;
}

namespace
{

/// Where a package's address led last time. The site gives a temporary link
/// for each request to it and counts those requests: one link serves a whole
/// package for as long as it lasts
std::mutex linksLock;
std::map<std::string, std::string> links;

std::vector<std::string> withoutCredentials(const std::vector<std::string>& headers);

} // namespace

bool fetchRange(const std::string& url, uint64_t offset, uint64_t length,
    const std::vector<std::string>& headers, std::string& out, std::string* error, long* status, int hops)
{
    startCurl();
    out.clear();

    if (hops == 0)
    {
        std::string known;
        {
            std::lock_guard<std::mutex> guard(linksLock);
            if (const auto found = links.find(url); found != links.end())
                known = found->second;
        }
        if (!known.empty())
        {
            if (fetchRange(known, offset, length, withoutCredentials(headers), out, error, status, 1))
                return true;
            // It ran out, most likely: ask for another
            std::lock_guard<std::mutex> guard(linksLock);
            links.erase(url);
            out.clear();
        }
    }
    out.reserve(static_cast<size_t>(length) + 1);

    CURL* curl = curl_easy_init();
    if (!curl)
    {
        if (error)
            *error = "libcurl would not start";
        return false;
    }

    Sink sink;
    sink.text  = &out;
    sink.limit = static_cast<size_t>(length) + 1;

    std::string location;
    struct curl_slist* list = nullptr;
    for (const std::string& header : headers)
        list = curl_slist_append(list, header.c_str());

    const std::string range = std::to_string(offset) + "-" + std::to_string(offset + length - 1);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &writeString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readLocation);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &location);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    if (length > 1024 * 1024)
    {
        // Slow is not stuck: a long stretch over weak Wi-Fi takes minutes
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 4096L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    }
    else
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 40L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    if (list)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
    useJar(curl);
    applyTls(curl);

    CURLcode result = curl_easy_perform(curl);
    long code       = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    if (status)
        *status = code;

    if (list)
        curl_slist_free_all(list);
    curl_easy_cleanup(curl);

    // The package route answers 302 to a temporary link: ask that instead,
    // plainly, since it never wanted the credentials
    if (!location.empty() && code >= 300 && code < 400 && hops < 3)
    {
        const std::string link = resolve(url, location);
        if (!fetchRange(link, offset, length, withoutCredentials(headers), out, error, status, hops + 1))
            return false;
        if (hops == 0)
        {
            std::lock_guard<std::mutex> guard(linksLock);
            if (links.size() > 64)
                links.clear();
            links[url] = link;
        }
        return true;
    }

    if (result == CURLE_WRITE_ERROR)
    {
        if (error)
            *error = "this server does not answer range requests, so the package cannot be read without "
                     "downloading all of it";
        return false;
    }
    if (result != CURLE_OK)
    {
        if (error)
            *error = curl_easy_strerror(result);
        return false;
    }
    if (code == 401 || code == 403)
    {
        if (error)
            *error = "the server answered " + std::to_string(code) + ": it wants credentials";
        return false;
    }
    if (code >= 400)
    {
        // The page that says no is not the file: handed on as bytes, "too many
        // requests" reads as a broken package
        if (error)
            *error = "the server answered " + std::to_string(code) + ": " + out.substr(0, 160);
        out.clear();
        return false;
    }
    return !out.empty();
}

namespace
{

struct Flow
{
    CURL* curl = nullptr;
    const std::function<bool(const char*, size_t)>* take = nullptr;
    uint64_t left = 0;
    std::string refusal; ///< what a page that is not the file says
};

size_t passOn(char* data, size_t size, size_t count, void* user)
{
    auto* flow         = static_cast<Flow*>(user);
    const size_t bytes = size * count;
    long code          = 0;
    curl_easy_getinfo(flow->curl, CURLINFO_RESPONSE_CODE, &code);
    if (code != 206)
    {
        if (flow->refusal.size() < 160)
            flow->refusal.append(data, std::min<size_t>(bytes, 160));
        return code >= 300 ? bytes : 0; // 200 is the whole file, not this part
    }
    if (bytes > flow->left || !(*flow->take)(data, bytes))
        return 0;
    flow->left -= bytes;
    return bytes;
}

} // namespace

bool streamRange(const std::string& url, uint64_t offset, uint64_t length, const std::vector<std::string>& headers,
    const std::function<bool(const char*, size_t)>& take, std::string& error)
{
    startCurl();
    std::string target = url;
    {
        std::lock_guard<std::mutex> guard(linksLock);
        if (const auto found = links.find(url); found != links.end())
            target = found->second;
    }

    for (int hop = 0; hop < 5; hop++)
    {
        CURL* curl = curl_easy_init();
        if (!curl)
        {
            error = "libcurl would not start";
            return false;
        }
        Flow flow { curl, &take, length, {} };
        std::string location;
        struct curl_slist* list = nullptr;
        for (const std::string& header : target == url ? headers : withoutCredentials(headers))
            list = curl_slist_append(list, header.c_str());

        const std::string range = std::to_string(offset) + "-" + std::to_string(offset + length - 1);
        curl_easy_setopt(curl, CURLOPT_URL, target.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
        curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &passOn);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &flow);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readLocation);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &location);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 256L * 1024L);
        curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        if (list)
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
        useJar(curl);
        applyTls(curl);

        const CURLcode result = curl_easy_perform(curl);
        long code             = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        if (list)
            curl_slist_free_all(list);
        curl_easy_cleanup(curl);

        if (code >= 300 && code < 400 && !location.empty())
        {
            target = resolve(target, location);
            std::lock_guard<std::mutex> guard(linksLock);
            links[url] = target;
            continue;
        }
        if (code >= 400)
        {
            error = "the server answered " + std::to_string(code) + ": " + flow.refusal;
            if (target == url)
                return false;
            // The temporary link ran out, most likely: ask for another
            target = url;
            std::lock_guard<std::mutex> guard(linksLock);
            links.erase(url);
            continue;
        }
        if (flow.left == 0)
            return true;
        error = code == 200 ? "this server does not answer range requests"
                : result != CURLE_OK ? curl_easy_strerror(result) : "the server sent less than it was asked for";
        return false;
    }
    return false;
}

std::string cookiesFor(const std::string& where)
{
    startCurl();

    std::string out;
    CURL* curl = curl_easy_init();
    if (!curl)
        return out;
    if (CURLSH* shared = jar())
        curl_easy_setopt(curl, CURLOPT_SHARE, shared);
    curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");

    struct curl_slist* cookies = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_COOKIELIST, &cookies) == CURLE_OK && cookies)
    {
        for (struct curl_slist* entry = cookies; entry; entry = entry->next)
        {
            // Netscape form: domain flag path secure expiry name value
            std::string line = entry->data;
            size_t fields[6];
            size_t at   = 0;
            int found   = 0;
            while (found < 6 && at < line.size())
            {
                size_t space = line.find('\t', at);
                if (space == std::string::npos)
                    break;
                fields[found++] = space;
                at              = space + 1;
            }
            if (found < 6)
                continue;
            // domain \t tailmatch \t path \t secure \t expires \t name \t value
            std::string domain = line.substr(0, fields[0]);
            std::string name   = line.substr(fields[4] + 1, fields[5] - fields[4] - 1);
            std::string value  = line.substr(fields[5] + 1);
            if (domain.find(where) == std::string::npos)
                continue;
            if (!out.empty())
                out += "; ";
            out += name + "=" + value;
        }
        curl_slist_free_all(cookies);
    }
    curl_easy_cleanup(curl);
    return out;
}

std::string connectivity()
{
#ifdef __SWITCH__
    NifmInternetConnectionType type;
    u32 strength = 0;
    NifmInternetConnectionStatus status;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &status)))
        return "";
    if (status == NifmInternetConnectionStatus_Connected)
        return "connected";
    if (status == NifmInternetConnectionStatus_ConnectingUnknown1 || status == NifmInternetConnectionStatus_ConnectingUnknown2 ||
        status == NifmInternetConnectionStatus_ConnectingUnknown3 || status == NifmInternetConnectionStatus_ConnectingUnknown4)
        return "connecting";
    return "not connected";
#else
    return "";
#endif
}

bool wired()
{
#ifdef __SWITCH__
    NifmInternetConnectionType type;
    u32 strength = 0;
    NifmInternetConnectionStatus status;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &status)))
        return false;
    return type == NifmInternetConnectionType_Ethernet;
#else
    return false;
#endif
}

std::string link()
{
#ifdef __SWITCH__
    NifmInternetConnectionType type;
    u32 strength = 0;
    NifmInternetConnectionStatus status;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &strength, &status)))
        return "";
    if (status != NifmInternetConnectionStatus_Connected)
        return type == NifmInternetConnectionType_WiFi ? "Wi-Fi, not connected" : "wired, not connected";

    std::string out = type == NifmInternetConnectionType_WiFi ? "Wi-Fi" : "wired";

    NifmNetworkProfileData profile = {};
    if (R_SUCCEEDED(nifmGetCurrentNetworkProfile(&profile)) && profile.network_name[0])
        out = std::string(profile.network_name, strnlen(profile.network_name, sizeof(profile.network_name)));

    // 0 is none, 1 weak, 2 fair, 3 good
    out += " · signal " + std::to_string(strength) + "/3";
    if (profile.ip_setting_data.mtu > 0)
        out += " · MTU " + std::to_string(profile.ip_setting_data.mtu);
    return out;
#else
    return "this machine";
#endif
}

bool resolveFailed(const std::string& error)
{
    return error.find("resolve") != std::string::npos || error.find("Resolve") != std::string::npos;
}

Response get(const std::string& url, long timeoutSeconds)
{
    return get(url, {}, timeoutSeconds);
}

Response get(const std::string& url, const std::vector<std::string>& headers, long timeoutSeconds)
{
    return get(url, headers, timeoutSeconds, "");
}

Response get(const std::string& url, const std::vector<std::string>& headers, long timeoutSeconds,
    const std::string& userAgent)
{
    startCurl();

    Response response;
    CURL* curl = curl_easy_init();
    if (!curl)
    {
        response.error = "libcurl would not start";
        return response;
    }

    Sink sink;
    sink.text = &response.body;

    struct curl_slist* list = nullptr;
    for (const std::string& header : headers)
        list = curl_slist_append(list, header.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent.empty() ? USER_AGENT : userAgent.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &writeString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readHeaders);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response.setCookies);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSeconds);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    useJar(curl);
    if (list)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
    applyTls(curl);

    CURLcode result = curl_easy_perform(curl);
    if (result == CURLE_COULDNT_RESOLVE_HOST)
    {
        // The console is often still bringing its connection up when the app
        // starts: one more try, a moment later, catches that
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        response.body.clear();
        result = curl_easy_perform(curl);
    }
    char* contentType = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &contentType) == CURLE_OK && contentType)
        response.contentType = contentType;

    char* effective = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective)
        response.url = effective;
    if (result != CURLE_OK)
    {
        response.error = curl_easy_strerror(result);
        if (result == CURLE_COULDNT_RESOLVE_HOST)
        {
            std::string state = connectivity();
            response.error += " — " + host(url) + " did not resolve";
            if (!state.empty())
                response.error += ", and the console says it is " + state;
        }
    }
    else
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);

    if (list)
        curl_slist_free_all(list);
    curl_easy_cleanup(curl);
    return response;
}

namespace
{

} // namespace

Download download(const std::string& url, const std::string& path,
    const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel,
    const std::vector<std::string>& headers, int hops, uint64_t resume)
{
    startCurl();

    Download result;
    relay::files::makeDirs(relay::paths::parent(path));

    // What is already on the card is kept when there is somewhere to continue
    // from: the server is asked for the rest, and the console does not fetch
    // 900 MB again because a connection dropped
    FILE* file = std::fopen(path.c_str(), resume > 0 ? "r+b" : "wb");
    if (!file)
    {
        result.error = "cannot write " + path;
        return result;
    }
    if (resume > 0)
    {
        if (ftruncate(fileno(file), static_cast<off_t>(resume)) != 0 ||
            std::fseek(file, static_cast<long>(resume), SEEK_SET) != 0)
        {
            std::fclose(file);
            result.error = "cannot continue the part already on the card";
            return result;
        }
    }

    CURL* curl = curl_easy_init();
    if (!curl)
    {
        std::fclose(file);
        result.error = "libcurl would not start";
        return result;
    }

    std::string body;
    Sink sink;
    sink.file   = file;
    sink.text   = &body;
    sink.cancel = const_cast<std::atomic<bool>*>(cancel);
    Transfer transfer;
    transfer.progress = &progress;
    transfer.cancel   = const_cast<std::atomic<bool>*>(cancel);

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &writeFile);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    // The redirect is followed here instead of by libcurl: a package route
    // answers 302 to a temporary link on another host, and that host answers
    // 400 to an Authorization header it never asked for
    std::string location;
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readLocation);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &location);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    // The card takes 16 KB at a time badly: fewer, larger writes, and small
    // protocol packets sent at once rather than waiting on Nagle
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 256L * 1024L);
    curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    if (resume > 0)
        curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(resume));
    useJar(curl);
    struct curl_slist* list = nullptr;
    for (const std::string& header : headers)
        list = curl_slist_append(list, header.c_str());
    if (list)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &onProgress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
    applyTls(curl);

    CURLcode code = curl_easy_perform(curl);

    // A name that will not resolve is a link that is not ready yet: the console
    // settles onto the access point a second or two after it thinks it has
    for (int attempt = 0; code == CURLE_COULDNT_RESOLVE_HOST && attempt < 4; attempt++)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(900 * (attempt + 1)));
        // Whatever the first attempt wrote goes, rather than sitting under a
        // shorter second one
        std::fflush(file);
        if (ftruncate(fileno(file), 0) == 0)
            std::rewind(file);
        code = curl_easy_perform(curl);
    }
    if (code == CURLE_ABORTED_BY_CALLBACK)
        result.cancelled = true;
    else if (code != CURLE_OK)
    {
        result.error = curl_easy_strerror(code);
        if (code == CURLE_COULDNT_RESOLVE_HOST)
        {
            std::string state = connectivity();
            result.error += " — " + host(url) + " did not resolve";
            if (!state.empty())
                result.error += ", and the console says it is " + state;
        }
    }
    else
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result.status);

    curl_off_t downloaded = 0;
    curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &downloaded);
    result.bytes = static_cast<uint64_t>(downloaded);

    // Short transfers read slow because the handshake is counted in them: a
    // 30 MB file at 3 MB/s spends more of its life connecting than a 3 GB one
    double negotiated = 0;
    if (curl_easy_getinfo(curl, CURLINFO_APPCONNECT_TIME, &negotiated) == CURLE_OK && negotiated > 0)
        result.handshake = negotiated;
    else
    {
        double connected = 0;
        if (curl_easy_getinfo(curl, CURLINFO_CONNECT_TIME, &connected) == CURLE_OK && connected > 0)
            result.handshake = connected;
    }

    if (list)
        curl_slist_free_all(list);
    curl_easy_cleanup(curl);
    std::fclose(file);

    // A temporary link: asked for plainly, with no credentials on it
    if (!location.empty() && result.status >= 300 && result.status < 400 && hops < 3)
    {
        relay::files::remove(path);
        std::vector<std::string> plain;
        for (const std::string& header : headers)
        {
            std::string lower = header.substr(0, header.find(':'));
            for (char& c : lower)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower == "authorization" || lower == "cookie")
                continue;
            plain.push_back(header);
        }
        return download(resolve(url, location), path, progress, cancel, plain, hops + 1);
    }

    // A redirect we would not follow leaves no file behind, and its status
    // alone reads like success
    if (result.error.empty() && result.status >= 300 && result.status < 400)
        result.error = "the server kept redirecting (HTTP " + std::to_string(result.status) +
                       ") instead of sending the file";
    else if (result.error.empty() && result.status >= 200 && result.status < 300 && result.bytes == 0)
        result.error = "the server answered " + std::to_string(result.status) + " and sent no data";

    if (!result.ok())
    {
        // A refused download is a sentence, not a silence: say the status,
        // and the body when it is short enough to read
        if (result.error.empty() && result.status > 0)
        {
            std::string said;
            if (body.size() > 0 && body.size() < 200)
                said = body;
            result.error = "the server answered " + std::to_string(result.status) +
                           (said.empty() ? "" : ": " + said);
        }
        relay::files::remove(path);
    }
    return result;
}

namespace
{

/// What a one-byte range probe wants to hear back: where the file really is,
/// and how big the server says it is
struct RangeAnswer
{
    std::string location;
    uint64_t total = 0;
};

size_t readRangeHeaders(char* data, size_t size, size_t count, void* user)
{
    auto* answer = static_cast<RangeAnswer*>(user);
    const std::string line(data, size * count);
    std::string lower;
    for (char c : line)
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    auto value = [&line](size_t from)
    {
        std::string out = line.substr(from);
        while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' '))
            out.pop_back();
        return out;
    };

    if (lower.compare(0, 10, "location: ") == 0)
        answer->location = value(10);
    else if (lower.compare(0, 14, "content-range:") == 0)
    {
        const std::string range = value(14);
        if (const size_t slash = range.find('/'); slash != std::string::npos)
            answer->total = std::strtoull(range.c_str() + slash + 1, nullptr, 10);
    }
    return size * count;
}

/// The probe asks for one byte and keeps none of it — and stops at a megabyte
/// if the server decided to send the whole file anyway, which is a server that
/// does not do ranges
size_t discardBytes(char* data, size_t size, size_t count, void* user)
{
    auto* scrap = static_cast<std::string*>(user);
    (void)data;
    if (scrap->size() + size * count > 1024 * 1024)
        return 0;
    scrap->append("x", 1);
    return size * count;
}

/// One slice of a file being fetched beside the others
struct Piece
{
    uint64_t from = 0;
    uint64_t to   = 0; ///< inclusive
    std::atomic<uint64_t> done{0};
    uint64_t written = 0; ///< where the next byte of the slice goes
    bool failed = false;
    std::string error;
};

/// What the slices share: the running total, the rate, and the order to stop
struct Together
{
    std::atomic<uint64_t> done{0};
    std::atomic<bool> stop{false};
    std::mutex lock;
    uint64_t lastDone   = 0;
    uint64_t lastMicros = 0;
    double rate         = 0;
    uint64_t total      = 0;
    const std::function<void(const Progress&)>* progress = nullptr;
};

/// What one slice's curl handle writes into. One handle, one lock: the card's
/// own filesystem will not take a write handle per slice, and at these speeds
/// the lock costs nothing.
struct PieceSink
{
    Piece* piece                    = nullptr;
    std::FILE* file                 = nullptr;
    std::mutex* fileLock            = nullptr;
    Together* together              = nullptr;
    std::function<void()>* report   = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    uint64_t at                     = 0; ///< where this chunk's first byte goes
    uint64_t written                = 0; ///< how much of that chunk has landed
};

size_t writePiece(char* data, size_t size, size_t count, void* user)
{
    auto* sink = static_cast<PieceSink*>(user);
    if (sink->together->stop.load() || (sink->cancel && sink->cancel->load()))
        return 0;

    const size_t bytes = size * count;
    bool written = false;
    {
        std::lock_guard<std::mutex> lock(*sink->fileLock);
        if (fseek(sink->file, static_cast<long>(sink->at + sink->written), SEEK_SET) == 0 &&
            std::fwrite(data, 1, bytes, sink->file) == bytes)
        {
            sink->written += bytes;
            written = true;
        }
    }
    if (!written)
    {
        sink->together->stop.store(true);
        return 0;
    }

    sink->piece->done += bytes;
    sink->together->done += bytes;
    (*sink->report)();
    return bytes;
}

/// The credentials come off when the shop hands over a temporary link on
/// another host: that host answers 400 to an Authorization it never asked for
std::vector<std::string> withoutCredentials(const std::vector<std::string>& headers)
{
    std::vector<std::string> plain;
    for (const std::string& header : headers)
    {
        std::string lower = header.substr(0, header.find(':'));
        for (char& c : lower)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower == "authorization" || lower == "cookie")
            continue;
        plain.push_back(header);
    }
    return plain;
}

} // namespace

namespace
{

/// Where a file really lives and how big it is, asked for without pulling any
/// of it: follows the shop's redirect and reads the size from a one-byte range
struct Opened
{
    bool ranged = false;
    std::string where;
    uint64_t total = 0;
    std::string error;
    long status = 0;
};

Opened openFile(const std::string& url, uint64_t expected, const std::vector<std::string>& headers)
{
    Opened opened;
    const std::vector<std::string> plain = withoutCredentials(headers);
    opened.where                         = url;
    opened.total                         = expected;

    startCurl();

    for (int hop = 0; hop < 4; hop++)
    {
        RangeAnswer answer;
        std::string scrap;
        const std::vector<std::string>& sent = hop == 0 ? headers : plain;

        CURL* curl = curl_easy_init();
        if (!curl)
        {
            opened.error = "libcurl would not start";
            return opened;
        }

        struct curl_slist* list = nullptr;
        list = curl_slist_append(list, "Range: bytes=0-0");
        for (const std::string& header : sent)
            list = curl_slist_append(list, header.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, opened.where.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readRangeHeaders);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &answer);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &discardBytes);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &scrap);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        useJar(curl);
        applyTls(curl);

        const CURLcode code = curl_easy_perform(curl);
        long status         = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_slist_free_all(list);
        curl_easy_cleanup(curl);
        opened.status = status;

        if (code == CURLE_WRITE_ERROR && status == 200)
        {
            opened.error = "the server ignores range requests";
            return opened;
        }
        if (code != CURLE_OK && !(status == 206 && answer.total > 0))
        {
            opened.error = curl_easy_strerror(code);
            return opened;
        }
        if (status >= 300 && status < 400 && !answer.location.empty())
        {
            opened.where = resolve(opened.where, answer.location);
            continue;
        }

        opened.ranged = status == 206 && answer.total > 0;
        if (answer.total > 0)
            opened.total = answer.total;
        if (!opened.ranged)
            opened.error = "the file cannot be fetched in slices";
        return opened;
    }

    opened.error = "the server kept redirecting";
    return opened;
}

} // namespace

Download downloadStream(const std::string& url, const Slice& slice, const ByteConsumer& consume,
    const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel,
    const std::vector<std::string>& headers, int connections, uint64_t each, int window)
{
    Download result;

    const Opened opened = openFile(url, slice.to >= slice.from ? slice.to - slice.from + 1 : 0, headers);
    if (!opened.ranged)
    {
        result.error = opened.error.empty() ? "the file cannot be fetched in slices" : opened.error;
        return result;
    }
    if (slice.to < slice.from || slice.from >= opened.total)
    {
        result.error = "the range asked for is not in the file";
        return result;
    }

    const uint64_t from = slice.from;
    const uint64_t to   = std::min(slice.to, opened.total - 1);
    const uint64_t size = to - from + 1;
    const std::vector<std::string> plain = withoutCredentials(headers);

    const int width     = connections < 1 ? 1 : connections;
    const int ahead     = window > 0 ? window : width + 2;
    const uint64_t step = each < 64 * 1024 ? 64 * 1024 : each;
    const uint64_t many = (size + step - 1) / step;

    struct Chunk
    {
        std::atomic<bool> done{ false };
        std::atomic<bool> failed{ false };
        std::string error;
        std::vector<unsigned char> bytes;
        uint64_t from = 0;
        uint64_t want = 0;
        size_t got    = 0;
    };

    std::mutex lock;
    std::condition_variable ready;
    std::vector<std::unique_ptr<Chunk>> chunks;
    chunks.reserve(static_cast<size_t>(std::min<uint64_t>(many, static_cast<uint64_t>(ahead) + 1)));

    std::atomic<uint64_t> claimed{ 0 };
    std::atomic<uint64_t> consumed{ 0 };
    std::atomic<bool> stop{ false };
    std::atomic<uint64_t> total{ 0 };
    uint64_t lastDone = 0;
    uint64_t lastAt   = micros();
    double rate       = 0;

    auto report = [&](bool force)
    {
        if (!progress)
            return;
        std::lock_guard<std::mutex> guard(lock);
        const uint64_t now = micros();
        if (force || (now > lastAt && now - lastAt >= 200000))
        {
            rate     = static_cast<double>(total.load() - lastDone) * 1e6 / static_cast<double>(now - lastAt > 0 ? now - lastAt : 1);
            lastDone = total.load();
            lastAt   = now;
        }
        Progress state;
        state.done  = total.load();
        state.total = size;
        state.rate  = force ? (lastDone > 0 ? rate : 0) : rate;
        progress(state);
    };

    // A bounded ring of chunks: the workers may run `ahead` chunks in front of
    // the consumer and no further
    std::vector<std::unique_ptr<Chunk>> ring;
    for (int i = 0; i < ahead; i++)
    {
        auto chunk  = std::make_unique<Chunk>();
        chunk->bytes.resize(static_cast<size_t>(step));
        ring.push_back(std::move(chunk));
    }

    struct ChunkSink
    {
        Chunk* chunk                 = nullptr;
        std::atomic<uint64_t>* total = nullptr;
    };

    auto writeChunk = +[](char* data, size_t size, size_t count, void* user) -> size_t
    {
        auto* mine         = static_cast<ChunkSink*>(user);
        const size_t bytes = size * count;
        if (mine->chunk->got + bytes > mine->chunk->bytes.size())
            return 0;
        std::memcpy(mine->chunk->bytes.data() + mine->chunk->got, data, bytes);
        mine->chunk->got += bytes;
        mine->total->fetch_add(bytes);
        return bytes;
    };

    std::vector<std::thread> workers;
    for (int worker = 0; worker < width; worker++)
    {
        workers.emplace_back([&]()
            {
            CURL* curl = curl_easy_init();
            if (!curl)
            {
                stop.store(true);
                ready.notify_all();
                return;
            }

            struct curl_slist* list = nullptr;
            for (const std::string& header : plain)
                list = curl_slist_append(list, header.c_str());

            curl_easy_setopt(curl, CURLOPT_URL, opened.where.c_str());
            curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
            if (list)
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
            curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 128L * 1024L);
            curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 512L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
            useJar(curl);
            applyTls(curl);

            while (!stop.load())
            {
                const uint64_t index = claimed.fetch_add(1);
                if (index >= many)
                    break;

                Chunk& chunk = *ring[static_cast<size_t>(index % static_cast<uint64_t>(ahead))];

                // Wait for the window to have room: the consumer must have
                // passed this slot's previous occupant
                {
                    std::unique_lock<std::mutex> guard(lock);
                    ready.wait(guard, [&]()
                        { return stop.load() || index < consumed.load() + static_cast<uint64_t>(ahead) ||
                                 (cancel && cancel->load()); });
                }
                if (stop.load() || (cancel && cancel->load()))
                    break;

                {
                    std::lock_guard<std::mutex> guard(lock);
                    chunk.from = from + index * step;
                    chunk.want = std::min(step, to + 1 - chunk.from);
                    chunk.got  = 0;
                    chunk.done.store(false);
                    chunk.failed.store(false);
                    chunk.error.clear();
                }

                const std::string range =
                    std::to_string(chunk.from) + "-" + std::to_string(chunk.from + chunk.want - 1);

                int attempts  = 0;
                CURLcode code = CURLE_OK;
                long status   = 0;
                while (true)
                {
                    curl_easy_setopt(curl, CURLOPT_RANGE,
                        (std::to_string(chunk.from + chunk.got) + "-" +
                            std::to_string(chunk.from + chunk.want - 1))
                            .c_str());

                    ChunkSink sink{ &chunk, &total };
                    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeChunk);
                    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
                    code = curl_easy_perform(curl);
                    status = 0;
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);

                    if (code == CURLE_OK && chunk.got == chunk.want)
                        break;
                    if (++attempts >= 5 || (cancel && cancel->load()) || stop.load())
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(400 * attempts));
                }

                if (code != CURLE_OK || chunk.got != chunk.want)
                {
                    std::lock_guard<std::mutex> guard(lock);
                    chunk.failed.store(true);
                    chunk.error  = code != CURLE_OK ? curl_easy_strerror(code) : "a chunk of the download came up short";
                    chunk.done.store(true);
                    stop.store(true);
                    ready.notify_all();
                    break;
                }

                {
                    std::lock_guard<std::mutex> guard(lock);
                    chunk.done.store(true);
                }
                ready.notify_all();
                report(false);
            }

            curl_slist_free_all(list);
            curl_easy_cleanup(curl);
            });
    }

    bool failed = false;
    for (uint64_t index = 0; index < many; index++)
    {
        Chunk& chunk = *ring[static_cast<size_t>(index % static_cast<uint64_t>(ahead))];
        {
            std::unique_lock<std::mutex> guard(lock);
            ready.wait(guard, [&]() { return chunk.done.load() || stop.load(); });
        }

        if (chunk.failed.load())
        {
            result.error = chunk.error;
            failed       = true;
            break;
        }
        if (cancel && cancel->load())
        {
            result.cancelled = true;
            failed           = true;
            break;
        }

        if (!consume(chunk.from, chunk.bytes.data(), chunk.got))
        {
            result.error = "the bytes could not be taken";
            failed       = true;
            break;
        }

        {
            std::lock_guard<std::mutex> guard(lock);
            consumed.store(index + 1);
        }
        ready.notify_all();
        report(false);
    }

    stop.store(true);
    ready.notify_all();
    for (std::thread& worker : workers)
        worker.join();

    if (failed)
        return result;

    result.status = 206;
    result.bytes  = size;
    return result;
}

Download downloadInPieces(const std::string& url, const std::string& path, uint64_t expected,
    const std::function<void(const Progress&)>& progress, const std::atomic<bool>* cancel,
    const std::vector<std::string>& headers, int connections, uint64_t resume)
{
    startCurl();

    Download result;
    const std::vector<std::string> plain = withoutCredentials(headers);

    std::string where = url;
    uint64_t total    = expected;
    bool ranged       = false;

    for (int hop = 0; hop < 4 && !ranged; hop++)
    {
        RangeAnswer answer;
        std::string scrap;
        const std::vector<std::string>& sent = hop == 0 ? headers : plain;

        CURL* curl = curl_easy_init();
        if (!curl)
        {
            result.error = "libcurl would not start";
            return result;
        }

        struct curl_slist* list = nullptr;
        list = curl_slist_append(list, "Range: bytes=0-0");
        for (const std::string& header : sent)
            list = curl_slist_append(list, header.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, where.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &readRangeHeaders);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &answer);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &discardBytes);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &scrap);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        useJar(curl);
        applyTls(curl);

        const CURLcode code = curl_easy_perform(curl);
        long status         = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_slist_free_all(list);
        curl_easy_cleanup(curl);

        // A server that ignored the one-byte range and started pouring the
        // file was cut off above: that is no range support, not a failure
        if (code == CURLE_WRITE_ERROR && status == 200)
        {
            result.error = "the server ignores range requests";
            return result;
        }

        // The answer to the probe is in its headers: a body that arrived short
        // (or not at all) still tells us the size and that ranges are spoken
        if (code != CURLE_OK && !(status == 206 && answer.total > 0))
        {
            result.error = curl_easy_strerror(code);
            return result;
        }

        if (status >= 300 && status < 400 && !answer.location.empty())
        {
            where = resolve(where, answer.location);
            continue;
        }

        ranged = status == 206 && answer.total > 0;
        if (answer.total > 0)
            total = answer.total;
        break;
    }

    if (!ranged)
    {
        result.error = "the file cannot be fetched in slices";
        return result;
    }

    // Small files are not worth four handshakes, and a shop's bandwith is not
    // ours to spend
    if (connections < 2 || total < 64ull * 1024 * 1024)
    {
        result.error = "the file is small enough for one connection";
        return result;
    }

    // The whole extent, reserved before a byte of it arrives: pieces write at
    // their own offsets, and a FAT chain grown by four writers is a slow chain
    // The file is grown as the slices arrive rather than reserved up front: on
    // a 1.4 GB package a FAT32 reservation is half a minute of apparent
    // nothing happening, which reads as a hung download and gets cancelled
    std::FILE* file = std::fopen(path.c_str(), resume > 0 ? "r+b" : "w+b");
    if (!file)
    {
        result.error = "cannot write " + path;
        return result;
    }
    if (resume >= total)
    {
        std::fclose(file);
        result.status = 206;
        result.bytes  = total;
        return result;
    }
    if (resume > 0 && ftruncate(fileno(file), static_cast<off_t>(resume)) != 0)
    {
        std::fclose(file);
        result.error = "cannot continue the part already on the card";
        return result;
    }

    Together together;
    std::mutex fileLock;
    together.done     = resume;
    together.total    = total;
    together.progress = &progress;

    std::vector<std::unique_ptr<Piece>> pieces;
    for (int i = 0; i < connections; i++)
        pieces.push_back(std::make_unique<Piece>());

    auto report = [&together]()
    {
        if (!together.progress || !*together.progress)
            return;
        std::lock_guard<std::mutex> lock(together.lock);
        const uint64_t now = micros();
        if (together.lastMicros == 0)
        {
            together.lastMicros = now;
            together.lastDone   = together.done.load();
        }
        else if (now > together.lastMicros && now - together.lastMicros >= 200000)
        {
            together.rate = static_cast<double>(together.done.load() - together.lastDone) * 1e6 /
                            static_cast<double>(now - together.lastMicros);
            together.lastDone   = together.done.load();
            together.lastMicros = now;
        }
        Progress state;
        state.done  = together.done.load();
        state.total = together.total;
        state.rate  = together.rate;
        (*together.progress)(state);
    };

    std::function<void()> reporter = report;

    // The connections take turns on chunks rather than owning a quarter of the
    // file each: the end of the file then never runs more than one chunk ahead
    // of what the card has actually allocated
    const uint64_t chunk  = 16ull * 1024 * 1024;
    const uint64_t chunks = (total + chunk - 1) / chunk;

    std::vector<std::thread> workers;
    for (int index = 0; index < connections; index++)
    {
        workers.emplace_back([&, index, held = pieces[static_cast<size_t>(index)].get()]()
            {
            CURL* curl = curl_easy_init();
            if (!curl)
            {
                held->failed = true;
                held->error  = "libcurl would not start";
                together.stop.store(true);
                return;
            }

            struct curl_slist* list = nullptr;
            for (const std::string& header : plain)
                list = curl_slist_append(list, header.c_str());

            curl_easy_setopt(curl, CURLOPT_URL, where.c_str());
            curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
            if (list)
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &writePiece);
            curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 256L * 1024L);
            curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 512L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
            useJar(curl);
            applyTls(curl);

            for (uint64_t part = static_cast<uint64_t>(index); part < chunks; part += static_cast<uint64_t>(connections))
            {
                if (together.stop.load() || (cancel && cancel->load()))
                {
                    curl_slist_free_all(list);
                    curl_easy_cleanup(curl);
                    return;
                }

                const uint64_t whole = part * chunk;
                if (whole + chunk <= resume)
                    continue; // behind what the card already holds
                const uint64_t from = std::max<uint64_t>(resume, whole);
                const uint64_t to   = std::min(total - 1, whole + chunk - 1);

                PieceSink sink;
                sink.piece    = held;
                sink.file     = file;
                sink.fileLock = &fileLock;
                sink.together = &together;
                sink.report   = &reporter;
                sink.cancel   = cancel;
                sink.at       = from;

                // A chunk that dies half way is picked up where it stopped
                // rather than starting the whole file again: on a radio that
                // drops a connection now and then, that is the difference
                // between a download that finishes and one that never does
                const uint64_t want = to - from + 1;
                CURLcode code       = CURLE_OK;
                long status         = 0;
                int attempts        = 0;
                while (true)
                {
                    curl_easy_setopt(curl, CURLOPT_RANGE,
                        (std::to_string(from + sink.written) + "-" + std::to_string(to)).c_str());
                    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);

                    code   = curl_easy_perform(curl);
                    status = 0;
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);

                    if (together.stop.load() || (cancel && cancel->load()))
                        break;
                    if (code == CURLE_OK && sink.written == want)
                        break;
                    // A server that answered with the whole file instead of the
                    // rest of it is not helping: stop rather than write it at
                    // the wrong place
                    if (status == 200 && from + sink.written > 0)
                    {
                        code = CURLE_PARTIAL_FILE;
                        break;
                    }
                    if (++attempts >= 5)
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(400 * attempts));
                }

                if (together.stop.load() || (cancel && cancel->load()))
                {
                    curl_slist_free_all(list);
                    curl_easy_cleanup(curl);
                    return;
                }
                if (code != CURLE_OK)
                {
                    held->failed = true;
                    held->error  = curl_easy_strerror(code);
                    together.stop.store(true);
                    curl_slist_free_all(list);
                    curl_easy_cleanup(curl);
                    return;
                }
                if (status != 206 && status != 200)
                {
                    held->failed = true;
                    held->error  = "the server answered " + std::to_string(status) + " to a chunk";
                    together.stop.store(true);
                    curl_slist_free_all(list);
                    curl_easy_cleanup(curl);
                    return;
                }
                if (sink.written != to - from + 1)
                {
                    held->failed = true;
                    held->error  = "a chunk of the download came up short";
                    together.stop.store(true);
                    curl_slist_free_all(list);
                    curl_easy_cleanup(curl);
                    return;
                }
            }

            curl_slist_free_all(list);
            curl_easy_cleanup(curl);
            });
    }

    for (std::thread& worker : workers)
        worker.join();

    std::fflush(file);
    std::fclose(file);

    if (cancel && cancel->load())
    {
        result.cancelled = true;
        relay::files::remove(path);
        return result;
    }

    if (together.stop.load())
    {
        for (const std::unique_ptr<Piece>& piece : pieces)
            if (piece->failed && result.error.empty())
                result.error = piece->error;
        if (result.error.empty())
            result.error = "a slice of the download failed";
        relay::files::remove(path);
        return result;
    }

    result.status = 206;
    result.bytes  = total;
    return result;
}

std::string resolve(const std::string& base, const std::string& link)
{
    if (link.empty())
        return base;
    if (link.compare(0, 7, "http://") == 0 || link.compare(0, 8, "https://") == 0)
        return link;

    // The origin of the base: scheme://host[:port]
    size_t schemeEnd = base.find("://");
    std::string origin;
    std::string basePath = "/";
    if (schemeEnd != std::string::npos)
    {
        size_t pathStart = base.find('/', schemeEnd + 3);
        if (pathStart == std::string::npos)
        {
            origin   = base;
            basePath = "/";
        }
        else
        {
            origin   = base.substr(0, pathStart);
            basePath = base.substr(pathStart);
        }
    }
    else
        return link;

    if (link[0] == '/')
        return origin + link;
    if (link[0] == '?')
        return origin + basePath + link;
    if (link[0] == '#')
        return base;

    size_t slash = basePath.find_last_of('/');
    std::string folder = slash == std::string::npos ? "/" : basePath.substr(0, slash + 1);
    if (folder.empty())
        folder = "/";
    return origin + folder + link;
}

std::string host(const std::string& url)
{
    size_t schemeEnd = url.find("://");
    size_t start     = schemeEnd == std::string::npos ? 0 : schemeEnd + 3;
    size_t end       = url.find('/', start);
    return url.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

bool decodeDataUrl(const std::string& url, std::string& bytes)
{
    bytes.clear();
    size_t comma = url.find(',');
    if (url.compare(0, 5, "data:") != 0 || comma == std::string::npos)
        return false;

    std::string meta = url.substr(5, comma - 5);
    std::string body = url.substr(comma + 1);
    if (meta.find("base64") == std::string::npos)
    {
        bytes = body;
        return true;
    }

    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int value = 0, bits = -8;
    for (char c : body)
    {
        if (c == '=')
            break;
        const char* found = std::strchr(table, c);
        if (!found)
            continue;
        value = (value << 6) + static_cast<int>(found - table);
        bits += 6;
        if (bits >= 0)
        {
            bytes += static_cast<char>((value >> bits) & 0xFF);
            bits -= 8;
        }
    }
    return !bytes.empty();
}

} // namespace relay::http
