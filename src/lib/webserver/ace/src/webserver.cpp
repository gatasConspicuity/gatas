#include "../webserver.hpp"
#include "etl/map.h"

/* System. */
#include <stdio.h>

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

Webserver *webserver;

/** Needed for captive portal */
//** Captive portal currently not used until a real usecase arrives*/
extern struct tcp_pcb *tcp_input_pcb;
inline etl::map<uint32_t, uint32_t, 4> captiveCheck;

/* Other consts */
constexpr etl::string_view X_GATAS_METHOD_DELETE = "X-Method: DELETE"; // Custom HTTP header for method intent
constexpr size_t MAX_POST_BODY_SIZE = GATAS::CONFIG_TEXT_CAPACITY;
constexpr etl::string_view iniHeader = "HTTP/1.0 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                                       "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
constexpr etl::string_view iniBusyResponse = "HTTP/1.0 429 Too Many Requests\r\n"
                                             "Content-Type: text/plain; charset=utf-8\r\n"
                                             "Retry-After: 1\r\nConnection: close\r\n\r\n"
                                             "Configuration is busy; retry shortly.\n";

// lwIP serializes these callbacks in its core context. Keep one response alive
// until fs_close_custom so another connection cannot overwrite its contents.
static char iniResponseBuffer[GATAS::CONFIG_TEXT_CAPACITY + iniHeader.size() + 1];
static bool iniResponseInUse = false;

static struct RequestContext_t
{
    void *connection;
    GATAS::ConfigPathString uri;
    enum
    {
        POST,
        DELETE
    } method;
    char buffer[MAX_POST_BODY_SIZE];
    size_t bufferPosition;
    size_t expectedContentLength;
    bool failed;
} requestContext;

/**
 * At this moment only one post request is supported at a time
 * Returns ERR_USE when another post is ongoing
 */
err_t httpd_post_begin(void *connection, const char *uri, const char *http_request,
                       u16_t http_request_len, int content_len, char *response_uri,
                       u16_t response_uri_len, u8_t *post_auto_wnd)
{
    LWIP_UNUSED_ARG(http_request_len);
    etl::string_view sv_uri(uri);
    etl::string_view sv_http_request(http_request);

    if (!sv_uri.starts_with("/api/"))
    {
        snprintf(response_uri, response_uri_len, "/error.json");
        return ERR_ARG;
    }

    if (requestContext.connection != nullptr)
    {
        snprintf(response_uri, response_uri_len, "/error.json");
        return ERR_USE; // Only one POST at a time
    }

    *post_auto_wnd = 1; // Must be set to 1
    requestContext.connection = connection;
    requestContext.uri = uri;
    requestContext.method = RequestContext_t::POST;
    requestContext.bufferPosition = 0;
    requestContext.expectedContentLength = content_len > 0 ? static_cast<size_t>(content_len) : 0;
    requestContext.failed = content_len <= 0 || static_cast<size_t>(content_len) >= sizeof(requestContext.buffer);

    // LWiP doesn't handle DELETE requests, so the Frontend must add this as a header to indicate a DELETE request within a POST
    if (sv_http_request.find(X_GATAS_METHOD_DELETE) != etl::string_view::npos)
    {
        requestContext.method = RequestContext_t::DELETE;
    }

    return ERR_OK;
}

/**
 * Copy received data into the requestContext buffer
 * Note: httpd_post_receive_data can be called multiple times for one requets
 *
 * A request which cannot be collected completely is consumed and marked as
 * failed. Returning ERR_OK prevents lwIP from retrying a body that can never fit.
 */
err_t httpd_post_receive_data(void *connection, struct pbuf *p)
{
    if (requestContext.connection == connection)
    {
        const size_t receivedLength = p->tot_len;
        if (requestContext.failed ||
            receivedLength > (sizeof(requestContext.buffer) - requestContext.bufferPosition - 1))
        {
            requestContext.failed = true;
        }
        else
        {
            auto copied = pbuf_copy_partial(p, requestContext.buffer + requestContext.bufferPosition, receivedLength, 0);
            if (copied != receivedLength)
            {
                requestContext.failed = true;
            }
            else
            {
                requestContext.bufferPosition += receivedLength;
            }
        }
    }
    pbuf_free(p);
    return ERR_OK;
}

/**
 * Handle the post finished request by calling the correct routines and doing the 'work'
 */
void httpd_post_finished(void *connection, char *response_uri, u16_t response_uri_len)
{
    bool requestSucceeded = false;

    if (requestContext.connection != connection)
    {
        snprintf(response_uri, response_uri_len, "/error.json");
        return;
    }

    auto path = CoreUtils::parsePath(requestContext.uri);
    if (!requestContext.failed && path.size() >= 3)
    {
        // Lookup can be cached externally if stable.
        auto *configModule = static_cast<Configuration *>(BaseModule::moduleByName(*webserver, path[1]));

        if (configModule)
        {
            if (requestContext.method == RequestContext_t::POST &&
                requestContext.bufferPosition == requestContext.expectedContentLength)
            {
                // Null terminate the buffer, httpd_post_receive_data ensures there is room.
                requestContext.buffer[requestContext.bufferPosition] = '\0';
                requestSucceeded = configModule->setData({requestContext.buffer, requestContext.bufferPosition}, requestContext.uri);
            }
            else if (requestContext.method == RequestContext_t::DELETE)
            {
                requestSucceeded = configModule->deleteData(requestContext.uri);
            }
        }
    }

    snprintf(response_uri, response_uri_len, requestSucceeded ? "/ok.json" : "/error.json");
    requestContext.connection = nullptr;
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

    BaseModule *module = BaseModule::moduleByName(*webserver, path[1].c_str());
    if (module == nullptr)
    {
        return 0;
    }

    memset(file, 0, sizeof(fs_file));
    if (ini && iniResponseInUse)
    {
        file->data = iniBusyResponse.data();
        file->len = iniBusyResponse.size();
        file->index = file->len;
        file->flags = FS_FILE_FLAGS_HEADER_INCLUDED;
        return 1;
    }

    const auto responseCapacity = ini ? GATAS::CONFIG_TEXT_CAPACITY + iniHeader.size() : Webserver::MAX_CONTENT_SIZE;
    if (ini)
    {
        iniResponseInUse = true;
        file->pextension = iniResponseBuffer;
        file->flags = FS_FILE_FLAGS_HEADER_INCLUDED;
    }
    else
    {
        file->pextension = mem_malloc(responseCapacity + 1);
    }

    if (file->pextension)
    {
        // Get the response and get it's size in the large buffer first
        etl::string_ext response((char *)file->pextension, responseCapacity);
        etl::string_stream stream(response);
        if (ini)
        {
            stream << iniHeader;
        }
        module->getData(stream, pathString);

        file->data = (const char *)file->pextension;
        file->len = response.size();
        file->index = file->len; // We set index to len to indicate that the complete file has been read and the server can send and close the response
        // file->flags = FS_FILE_FLAGS_HEADER_PERSISTENT;
        return 1;
    }
    else
    {
        webserver->statistics.memAllocErr += 1;
    }
    return 0;
}

void fs_close_custom(fs_file *file)
{
    if (file && file->pextension)
    {
        if (file->pextension == iniResponseBuffer)
        {
            iniResponseInUse = false;
        }
        else
        {
            mem_free(file->pextension);
        }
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
