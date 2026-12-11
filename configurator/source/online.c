#include <vitasdk.h>
#include <sys/socket.h>
#include <curl/curl.h>
#include <openssl/pem.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "online.h"
#include "taiconfig.h"

#define REPO         "Fanatiikon/vita-auto-launcher"
// not ".../releases/latest": that one leaves out pre-releases
#define NEWEST_URL   "https://api.github.com/repos/" REPO "/releases?per_page=1"
#define DOWNLOAD_URL "https://github.com/" REPO "/releases/download/%s/%s"
#define CA_FILE      "app0:certs/cacert.pem"
#define MAX_DOWNLOAD (2 * 1024 * 1024)

// The toolkit's inet_pton accepts host names as if they were addresses. curl then leaves the
// site's name out of the secure handshake and servers refuse it. This one is strict.
// (Linked in place of the original with --wrap=inet_pton.)
int __real_inet_pton(int family, const char *text, void *out);

int __wrap_inet_pton(int family, const char *text, void *out) {
    if (family != AF_INET)
        return strchr(text, ':') ? __real_inet_pton(family, text, out) : 0;
    unsigned a, b, c, d;
    char extra;
    if (sscanf(text, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return 0;
    unsigned char *bytes = out;
    bytes[0] = a;
    bytes[1] = b;
    bytes[2] = c;
    bytes[3] = d;
    return 1;
}

// Each certificate held in memory takes up a system lock, and the Vita runs out of those long
// before the whole list is loaded. So only the authorities behind GitHub are loaded, with a few
// spares in case they change.
static const char *const AUTHORITIES[] = { "GTS Root", "GlobalSign", "ISRG Root", "USERTrust", "Sectigo",
                                           "DigiCert Global", "SSL.com", "Amazon Root" };

static CURLcode add_certificates(CURL *curl, void *ssl_context, void *user) {
    X509_STORE *store = SSL_CTX_get_cert_store((SSL_CTX *)ssl_context);
    int added = 0;
    SceUID fd = sceIoOpen(CA_FILE, SCE_O_RDONLY, 0);
    if (fd < 0 || !store)
        return CURLE_SSL_CACERT_BADFILE;
    int size = sceIoLseek32(fd, 0, SCE_SEEK_END);
    sceIoLseek32(fd, 0, SCE_SEEK_SET);
    char *pem = size > 0 ? malloc(size) : NULL;
    BIO *bio = pem && sceIoRead(fd, pem, size) == size ? BIO_new_mem_buf(pem, size) : NULL;
    sceIoClose(fd);
    X509 *cert;
    while (bio && (cert = PEM_read_bio_X509(bio, NULL, NULL, NULL))) {
        char name[256] = "";
        X509_NAME_oneline(X509_get_subject_name(cert), name, sizeof(name));
        for (unsigned i = 0; i < sizeof(AUTHORITIES) / sizeof(AUTHORITIES[0]); i++)
            if (strstr(name, AUTHORITIES[i])) {
                added += X509_STORE_add_cert(store, cert) == 1;
                break;
            }
        X509_free(cert);
    }
    BIO_free(bio);
    free(pem);
    return added ? CURLE_OK : CURLE_SSL_CACERT_BADFILE;
}

static size_t collect(char *chunk, size_t size, size_t n, void *user) {
    Download *d = user;
    size_t add = size * n;
    if (d->size + add > MAX_DOWNLOAD)
        return 0;
    unsigned char *grown = realloc(d->data, d->size + add + 1);
    if (!grown)
        return 0;
    memcpy(grown + d->size, chunk, add);
    d->data = grown;
    d->size += add;
    d->data[d->size] = 0;
    return add;
}

// The network is only set up once something needs it.
static int connected(void) {
    static char net_memory[1024 * 1024];
    static int started;
    if (!started) {
        sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
        SceNetInitParam param = { net_memory, sizeof(net_memory), 0 };
        sceNetInit(&param);
        sceNetCtlInit();
        curl_global_init(CURL_GLOBAL_DEFAULT);
        started = 1;
    }
    int state = 0;
    return sceNetCtlInetGetState(&state) >= 0 && state == SCE_NETCTL_STATE_CONNECTED;
}

// Returns the HTTP status, or -1.
static int fetch(const char *url, Download *out) {
    out->data = NULL;
    out->size = 0;
    CURL *curl = curl_easy_init();
    if (!curl)
        return -1;
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
    curl_easy_setopt(curl, CURLOPT_CAPATH, NULL);
    curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, add_certificates);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "VitaAutoLauncher");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK || !out->data) {
        free(out->data);
        out->data = NULL;
        return -1;
    }
    return (int)code;
}

int online_check(Release *plugin, Release *cover) {
    if (!connected())
        return ONLINE_OFFLINE;
    Download d;
    int result = ONLINE_FAILED;
    if (fetch(NEWEST_URL, &d) == 200 &&
        release_parse((const char *)d.data, PLUGIN_FILE, plugin) &&
        release_parse((const char *)d.data, COVER_FILE, cover))
        result = release_newer(plugin->tag, VAL_VERSION) ? ONLINE_NEWER : ONLINE_CURRENT;
    free(d.data);
    return result;
}

int online_get(const Release *release, const char *file, Download *out) {
    char url[256];
    snprintf(url, sizeof(url), DOWNLOAD_URL, release->tag, file);
    if (fetch(url, out) == 200 && out->size == (size_t)release->size && out->size > 4 &&
        memcmp(out->data, "SCE", 4) == 0) {
        unsigned char sum[SHA256_DIGEST_LENGTH];
        char hex[2 * SHA256_DIGEST_LENGTH + 1];
        SHA256(out->data, out->size, sum);
        for (int i = 0; i < SHA256_DIGEST_LENGTH; i++)
            snprintf(hex + 2 * i, 3, "%02x", sum[i]);
        if (strcmp(hex, release->sha256) == 0)
            return 1;
    }
    free(out->data);
    out->data = NULL;
    return 0;
}
