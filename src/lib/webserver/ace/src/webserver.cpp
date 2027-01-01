#include "../webserver.hpp"
#include "etl/map.h"

/* System. */
#include <cstdio>

/* LWIP. */
#include "lwipopts.h"
#include "lwip/tcp.h"
#include "lwip/apps/httpd.h"
#include "lwip/apps/fs.h"
// #include "lwip/apps/mdns.h"

/* Pico. */
#include "pico/cyw43_arch.h"

/* GATAS. */
#include "ace/coreutils.hpp"
#include "ace/lwipraiilock.hpp"
#include "ace/poolallocator.hpp"

Webserver *webserver;

/** Needed for captive portal */
//** Captive portal currently not used until a real usecase arrives*/
extern struct tcp_pcb *tcp_input_pcb;
inline etl::map<uint32_t, uint32_t, 4> captiveCheck;

namespace
{
constexpr etl::string_view X_GATAS_METHOD_DELETE = "X-Method: DELETE"; // Custom HTTP header for method intent
constexpr size_t SMALL_BUFFER_SIZE = 1024;
constexpr size_t LARGE_BUFFER_SIZE = GATAS::CONFIG_TEXT_CAPACITY;
constexpr size_t SMALL_BUFFER_COUNT = 2;
constexpr size_t LARGE_BUFFER_COUNT = 1;
using RequestPool = MultiPoolAllocator<PoolSpec<SMALL_BUFFER_SIZE, SMALL_BUFFER_COUNT>,
                                       PoolSpec<LARGE_BUFFER_SIZE, LARGE_BUFFER_COUNT>>;
RequestPool requestPool;

// lwIP serializes the HTTP callbacks. Connection slots only track POST state.
struct RequestContext
{
    void *connection = nullptr;
    GATAS::ConfigPathString uri;
    PoolOwnedPtr<RequestPool, char> body;
    size_t receivedLength = 0;
    size_t expectedLength = 0;
    bool deleting = false;
    bool failed = false;
};
RequestContext requests[SMALL_BUFFER_COUNT + LARGE_BUFFER_COUNT];

RequestContext *findRequest(void *connection)
{
    for (auto &request : requests)
    {
        if (request.connection == connection)
        {
            return &request;
        }
    }
    return nullptr;
}
}

err_t httpd_post_begin(void *connection, const char *uri, const char *http_request,
                       u16_t http_request_len, int content_len, char *response_uri,
                       u16_t response_uri_len, u8_t *post_auto_wnd)
{
    LWIP_UNUSED_ARG(http_request_len);
    if (!etl::string_view(uri).starts_with("/api/") || content_len <= 0 ||
        static_cast<size_t>(content_len) >= LARGE_BUFFER_SIZE)
    {
        snprintf(response_uri, response_uri_len, "/error.json");
        return ERR_ARG;
    }

    auto *request = findRequest(nullptr);
    if (!request)
    {
        snprintf(response_uri, response_uri_len, "/error.json");
        return ERR_USE;
    }

    const bool deleting = etl::string_view(http_request).find(X_GATAS_METHOD_DELETE) != etl::string_view::npos;
    const auto bodyLength = static_cast<size_t>(content_len);
    if (!deleting)
    {
        auto *body = static_cast<char *>(requestPool.alloc(bodyLength + 1));
        if (!body)
        {
            ++webserver->statistics.memAllocErr;
            snprintf(response_uri, response_uri_len, "/error.json");
            return ERR_MEM;
        }
        request->body.adopt(requestPool, body);
    }

    request->connection = connection;
    request->uri = uri;
    request->expectedLength = bodyLength;
    request->deleting = deleting;
    *post_auto_wnd = 1;
    return ERR_OK;
}

err_t httpd_post_receive_data(void *connection, struct pbuf *p)
{
    auto *request = findRequest(connection);
    if (request && !request->failed)
    {
        const auto length = p->tot_len;
        if (length > request->expectedLength - request->receivedLength ||
            (!request->deleting && pbuf_copy_partial(p, request->body.get() + request->receivedLength, length, 0) != length))
        {
            request->failed = true;
        }
        else
        {
            request->receivedLength += length;
        }
    }
    pbuf_free(p);
    return ERR_OK;
}

void httpd_post_finished(void *connection, char *response_uri, u16_t response_uri_len)
{
    auto *request = findRequest(connection);
    bool requestSucceeded = false;
    if (request)
    {
        // lwIP also calls this when a connection closes during an upload.
        if (!request->failed && request->receivedLength == request->expectedLength)
        {
            auto path = CoreUtils::parsePath(request->uri);
            if (path.size() >= 3)
            {
                auto *module = BaseModule::moduleByName(*webserver, path[1]);
                if (module)
                {
                    if (request->deleting)
                    {
                        if (path[1] == Configuration::NAME)
                        {
                            requestSucceeded = static_cast<Configuration *>(module)->deleteData(request->uri);
                        }
                    }
                    else
                    {
                        auto *body = request->body.get();
                        body[request->receivedLength] = '\0';
                        requestSucceeded = module->setData({body, request->receivedLength}, request->uri);
                    }
                }
            }
        }
        *request = RequestContext{};
    }
    snprintf(response_uri, response_uri_len, requestSucceeded ? "/ok.json" : "/error.json");
}

// ******************************************
// /API Get handling
// ******************************************
extern struct fsdata_file file_captive_html[];
extern struct fsdata_file file_ios_html[];
const uint8_t IS_ACCEPTED = 1 << 1;

int handle_captive(fs_file *file, const etl::ivector<GATAS::Modulename> &path)
{
    // How captive works. All devices test a URL and see what content is returned. If the unexpected content is returned, it's assumed it need to be captive:
    // For iOS: iOS loads hotspot-detect.html -> GaTas shows something different -> iOS Opens loading the page GaTas returns a landing page with redirect -> iOS still showing captive, follows redirect and shows GATAS
    // for Android: Android checks generate_204 -> GaTas returns something different -> Keep portal open, but service pages
    // For Android it would be nice to start using DHCP_OPT_CAPTIVE_PORTAL see dhcpserver.c
    uint32_t remoteAddress = tcp_input_pcb->remote_ip.addr;
    if (captiveCheck[remoteAddress] & IS_ACCEPTED)
    {
        return 0;
    }

    // if (!(captiveCheck[remoteAddress] & IS_CAPTIVE))
    // {
    //     const etl::vector captivePaths{ "generate_204", "gen_204", "hotspot-detect", "ios", "captive" };
    //     // Search for the pathFront in the captivePaths vector
    //     if (etl::find(captivePaths.cbegin(), captivePaths.cend(), path.front()) != captivePaths.cend())
    //     {
    //         captiveCheck[remoteAddress] |= IS_CAPTIVE;
    //     }
    // }

    const struct fsdata_file *captiveDocument;
    if (path.front() == "hotspot-detect") // IOS, set to accepted so the connection is accepted
    {
        captiveDocument = &file_ios_html[0];
        captiveCheck[remoteAddress] |= IS_ACCEPTED;
    }
    else if (path.front() == "generate_204" || path.front() == "gen_204") // Android, accept the captive.
    {
        captiveDocument = &file_captive_html[0];
        captiveCheck[remoteAddress] |= IS_ACCEPTED;
    }
    else
    {
        return 0;
    }

    // Setup file for sending
    file->data = (const char *)captiveDocument[0].data;
    file->len = captiveDocument[0].len;
    file->index = captiveDocument[0].len;
    file->flags = FS_FILE_FLAGS_HEADER_INCLUDED;
    return 1;
}

int fs_open_custom(fs_file *file, const char *name)
{

    auto pathString = GATAS::ConfigPathString(name);
    auto path = CoreUtils::parsePath(pathString);

    // Test if this is an request for api data requests
    if (path.size() < 3)
    {
        return 0;
    }

    // TODO: Test and handle captive portal
    // Was stable for iOS, but for Android it worked fine okish, but it didn't feel intuitive yet
    // if (handle_captive(file, path))
    // {
    //     return 1;
    // }

    // GaTas API calls
    const bool ini = path[1] == "Config" && path.back() == "ini";
    if ((!ini && path.back() != "json") || path.front() != "api")
    {
        return 0;
    }

    BaseModule *module = BaseModule::moduleByName(*webserver, path[1]);
    if (module == nullptr)
    {
        return 0;
    }

    memset(file, 0, sizeof(fs_file));
    const auto firstSize = pathString == "/api/Config.ini" ? LARGE_BUFFER_SIZE : SMALL_BUFFER_SIZE;
    for (auto size = firstSize; ; size = LARGE_BUFFER_SIZE)
    {
        auto *buffer = static_cast<char *>(requestPool.alloc(size));
        if (!buffer)
        {
            ++webserver->statistics.memAllocErr;
            break;
        }

        etl::string_ext response(buffer, size);
        etl::string_stream stream(response);
        module->getData(stream, pathString);
        if (!response.is_truncated())
        {
            file->pextension = buffer;
            file->data = buffer;
            file->len = response.size();
            file->index = file->len;
            return 1;
        }

        requestPool.release(buffer);
        if (size == LARGE_BUFFER_SIZE)
        {
            break;
        }
    }

    static constexpr etl::string_view unavailable =
        "HTTP/1.0 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    file->data = unavailable.data();
    file->len = unavailable.size();
    file->index = file->len;
    file->flags = FS_FILE_FLAGS_HEADER_INCLUDED;
    return 1;
}

void fs_close_custom(fs_file *file)
{
    if (file && file->pextension)
    {
        requestPool.release(file->pextension);
        file->pextension = nullptr;
    }
}

int fs_read_custom(struct fs_file *file, char *buffer, int count)
{
    GATAS_INFO("not implemented in this example configuration");
    LWIP_ASSERT("not implemented in this example configuration", 0);
    LWIP_UNUSED_ARG(file);
    LWIP_UNUSED_ARG(buffer);
    LWIP_UNUSED_ARG(count);
    /* Return
       - FS_READ_EOF if all bytes have been read
       - FS_READ_DELAYED if reading is delayed (call 'tcpip_callback(callback_fn, callback_arg)' when done) */
    /* all bytes read already */
    return FS_READ_EOF;
}

void Webserver::getData(etl::string_stream &stream, const etl::string_view path) const
{
    (void)path;
    const auto modules = BaseModule::registeredModules();
    stream << "{";
    stream << "\"modules\":{";

    for (size_t i = 0; i < modules.size(); ++i)
    {
        if (i)
        {
            stream << ",";
        }
        stream << "\"" << modules[i].name << "\": {\"poststatus\": " << static_cast<uint8_t>(BaseModule::moduleStatus(i).result) << "}";
    }
    stream << "}";
    stream << ",\"memAlloc:err\":" << statistics.memAllocErr;
    stream << "}";
}

GATAS::PostConstruct Webserver::postConstruct()
{
    webserver = this;
    return GATAS::PostConstruct::OK;
}

void Webserver::start()
{
    {
        LwipRAIILock lock;
        httpd_init();
    }
    getBus().subscribe(*this);
};

void Webserver::on_receive_unknown(const etl::imessage &msg)
{
    (void)msg;
}
