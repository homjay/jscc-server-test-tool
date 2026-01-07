/**
 * Deep JSCC Server API test client (C version)
 *
 * Build: gcc -o test_api test_api.c -lcurl
 * Run:   ./test_api [host] [port] [scheme]
 *
 * Dependency: libcurl-dev
 *   Ubuntu: sudo apt install libcurl4-openssl-dev
 */

#define _GNU_SOURCE  // Enable memmem and other GNU extensions

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>

#define DEFAULT_SCHEME "http"
#define DEFAULT_HOST "localhost"
#define DEFAULT_PORT 28000
#define IMAGE_PATH "assets/kodim07.png"
#define TMP_DIR "tmp"
#define CHUNK_SIZE (100 * 1024)  // 100KB

// Response buffer helper
typedef struct {
    char *data;
    size_t size;
} ResponseBuffer;

// libcurl write callback
static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t realsize = size * nmemb;
    ResponseBuffer *buf = (ResponseBuffer *)userp;
    
    char *ptr = realloc(buf->data, buf->size + realsize + 1);
    if (!ptr) {
        fprintf(stderr, "Memory allocation failed\n");
        return 0;
    }
    
    buf->data = ptr;
    memcpy(&(buf->data[buf->size]), contents, realsize);
    buf->size += realsize;
    buf->data[buf->size] = 0;
    
    return realsize;
}

// Initialize response buffer
ResponseBuffer* init_buffer() {
    ResponseBuffer *buf = malloc(sizeof(ResponseBuffer));
    buf->data = malloc(1);
    buf->size = 0;
    return buf;
}

// Free response buffer
void free_buffer(ResponseBuffer *buf) {
    if (buf) {
        free(buf->data);
        free(buf);
    }
}

// Extract the payload of a named part from a multipart response; returns -1 on failure
int extract_part(const char *data, size_t data_size, const char *part_name, 
                 char **out_data, size_t *out_size) {
    char marker[256];
    snprintf(marker, sizeof(marker), "name=\"%s\"", part_name);
    
    // Locate part marker
    const char *part_start = memmem(data, data_size, marker, strlen(marker));
    if (!part_start) {
        return -1;
    }
    
    // Jump to content start (after CRLFCRLF)
    const char *content_marker = "\r\n\r\n";
    size_t remaining = data_size - (part_start - data);
    const char *content_start = memmem(part_start, remaining, content_marker, 4);
    if (!content_start) {
        return -1;
    }
    content_start += 4;
    
    // Find next boundary
    const char *boundary = "--frame-boundary";
    remaining = data_size - (content_start - data);
    const char *content_end = memmem(content_start, remaining, boundary, strlen(boundary));
    if (!content_end) {
        content_end = data + data_size;
    }
    
    // Trim trailing CRLF
    if (content_end - content_start >= 2 && 
        content_end[-2] == '\r' && content_end[-1] == '\n') {
        content_end -= 2;
    }
    
    *out_size = content_end - content_start;
    *out_data = malloc(*out_size);
    if (!*out_data) {
        return -1;
    }
    memcpy(*out_data, content_start, *out_size);
    
    return 0;
}

// Read file into memory
char* read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    
    char *data = malloc(*size);
    if (!data) {
        fclose(f);
        return NULL;
    }
    
    fread(data, 1, *size, f);
    fclose(f);
    return data;
}

// Write buffer to file
int write_file(const char *path, const char *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        return -1;
    }
    fwrite(data, 1, size, f);
    fclose(f);
    return 0;
}

// Health check
int test_health(const char *scheme, const char *host, int port) {
    printf("\n=== Health Check ===\n");
    
    CURL *curl = curl_easy_init();
    if (!curl) {
        fprintf(stderr, "Failed to initialize curl\n");
        return -1;
    }
    
    char url[256];
    snprintf(url, sizeof(url), "%s://%s:%d/", scheme, host, port);
    
    ResponseBuffer *buf = init_buffer();
    
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, buf);
    
    CURLcode res = curl_easy_perform(curl);
    
    if (res != CURLE_OK) {
        fprintf(stderr, "Request failed: %s\n", curl_easy_strerror(res));
        free_buffer(buf);
        curl_easy_cleanup(curl);
        return -1;
    }
    
    printf("Response: %s\n", buf->data);
    
    int success = strstr(buf->data, "\"status\": \"running\"") != NULL ||
                  strstr(buf->data, "\"status\":\"running\"") != NULL;
    
    if (success) {
        printf("[INFO] Server is running\n");
    } else {
        fprintf(stderr, "[ERROR] Unexpected server response\n");
    }
    
    free_buffer(buf);
    curl_easy_cleanup(curl);
    return success ? 0 : -1;
}

// Exercise encode endpoint
int test_encode(const char *scheme, const char *host, int port, char **symbols_data, size_t *symbols_size) {
    printf("\n=== Encode Test ===\n");
    
    // Read source image
    size_t image_size;
    char *image_data = read_file(IMAGE_PATH, &image_size);
    if (!image_data) {
        fprintf(stderr, "[ERROR] Failed to read image: %s\n", IMAGE_PATH);
        return -1;
    }
    printf("[INFO] Image size: %zu bytes\n", image_size);
    
    CURL *curl = curl_easy_init();
    if (!curl) {
        free(image_data);
        return -1;
    }
    
    char url[256];
    snprintf(url, sizeof(url), "%s://%s:%d/api/v1/encode", scheme, host, port);
    
    // Build multipart form
    curl_mime *form = curl_mime_init(curl);
    curl_mimepart *field;
    
    // Add image payload
    field = curl_mime_addpart(form);
    curl_mime_name(field, "image");
    curl_mime_data(field, image_data, image_size);
    curl_mime_filename(field, "test.png");
    curl_mime_type(field, "image/png");
    
    // Add config field
    field = curl_mime_addpart(form);
    curl_mime_name(field, "config");
    curl_mime_data(field, "{\"image_id\": \"c_test_001\", \"width\": 768, \"height\": 512}", CURL_ZERO_TERMINATED);
    
    ResponseBuffer *buf = init_buffer();
    
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_MIMEPOST, form);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, buf);
    
    printf("[INFO] Sending encode request...\n");
    CURLcode res = curl_easy_perform(curl);
    
    free(image_data);
    
    if (res != CURLE_OK) {
        fprintf(stderr, "[ERROR] Request failed: %s\n", curl_easy_strerror(res));
        free_buffer(buf);
        curl_mime_free(form);
        curl_easy_cleanup(curl);
        return -1;
    }
    
    long http_code;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    printf("[INFO] HTTP status: %ld\n", http_code);
    printf("[INFO] Response size: %zu bytes\n", buf->size);
    
    if (http_code != 200) {
        fprintf(stderr, "[ERROR] Encode failed\n");
        free_buffer(buf);
        curl_mime_free(form);
        curl_easy_cleanup(curl);
        return -1;
    }
    
    // Extract symbols part
    if (extract_part(buf->data, buf->size, "symbols", symbols_data, symbols_size) < 0) {
        fprintf(stderr, "[ERROR] Failed to extract symbols data\n");
        free_buffer(buf);
        curl_mime_free(form);
        curl_easy_cleanup(curl);
        return -1;
    }
    
    printf("[INFO] Symbols size: %zu bytes\n", *symbols_size);
    
    // Persist symbols to disk
    char symbols_path[256];
    snprintf(symbols_path, sizeof(symbols_path), "%s/symbols_c.bin", TMP_DIR);
    write_file(symbols_path, *symbols_data, *symbols_size);
    printf("[INFO] Saved symbols to: %s\n", symbols_path);
    
    free_buffer(buf);
    curl_mime_free(form);
    curl_easy_cleanup(curl);
    return 0;
}

// Exercise decode endpoint
int test_decode(const char *scheme, const char *host, int port, const char *symbols_data, size_t symbols_size) {
    printf("\n=== Decode Test ===\n");
    
    size_t offset = 0;
    int fragment_id = 0;
    
    printf("[INFO] Total payload: %zu bytes, chunk size: %d bytes\n", symbols_size, CHUNK_SIZE);
    
    while (offset < symbols_size) {
        size_t chunk_size = CHUNK_SIZE;
        if (offset + chunk_size > symbols_size) {
            chunk_size = symbols_size - offset;
        }
        
        CURL *curl = curl_easy_init();
        if (!curl) return -1;
        
        char url[256];
        snprintf(url, sizeof(url), "%s://%s:%d/api/v1/decode", scheme, host, port);
        
        // Build config payload
        char config[512];
        snprintf(config, sizeof(config),
            "{\"image_id\": \"c_test_001\", \"width\": 768, \"height\": 512, "
            "\"fragment_id\": %d, \"length\": %zu}",
            fragment_id, chunk_size / 2);
        
        // Build multipart form
        curl_mime *form = curl_mime_init(curl);
        curl_mimepart *field;
        
        field = curl_mime_addpart(form);
        curl_mime_name(field, "chunk");
        curl_mime_data(field, symbols_data + offset, chunk_size);
        curl_mime_filename(field, "chunk.bin");
        curl_mime_type(field, "application/octet-stream");
        
        field = curl_mime_addpart(form);
        curl_mime_name(field, "config");
        curl_mime_data(field, config, CURL_ZERO_TERMINATED);
        
        ResponseBuffer *buf = init_buffer();
        
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_MIMEPOST, form);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, buf);
        
        printf("[INFO] Sending chunk %d: offset=%zu, size=%zu\n", fragment_id, offset, chunk_size);
        
        CURLcode res = curl_easy_perform(curl);
        
        if (res != CURLE_OK) {
            fprintf(stderr, "[ERROR] Request failed: %s\n", curl_easy_strerror(res));
            free_buffer(buf);
            curl_mime_free(form);
            curl_easy_cleanup(curl);
            return -1;
        }
        
        // Check for completion flag
        if (memmem(buf->data, buf->size, "completed", 9) != NULL) {
            printf("[INFO] Decode completed\n");
            
            // Extract image
            char *image_data;
            size_t image_size;
            if (extract_part(buf->data, buf->size, "image", &image_data, &image_size) == 0) {
                char image_path[256];
                snprintf(image_path, sizeof(image_path), "%s/restored_c.png", TMP_DIR);
                write_file(image_path, image_data, image_size);
                printf("[INFO] Saved image: %s (%zu bytes)\n", image_path, image_size);
                free(image_data);
            }
            
            free_buffer(buf);
            curl_mime_free(form);
            curl_easy_cleanup(curl);
            return 0;
        }
        
        free_buffer(buf);
        curl_mime_free(form);
        curl_easy_cleanup(curl);
        
        offset += chunk_size;
        fragment_id++;
    }
    
    fprintf(stderr, "[WARN] Decode did not complete\n");
    return -1;
}

// Ensure tmp directory exists
void ensure_tmp_dir() {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "mkdir -p %s", TMP_DIR);
    system(cmd);
}

// Load configuration from .env
void load_env(char *scheme, int scheme_size, char *host, int host_size, int *port) {
    FILE *f = fopen(".env", "r");
    if (!f) {
        return;  // No file -> keep defaults
    }
    
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        // Skip comments and blanks
        if (line[0] == '#' || line[0] == '\n') continue;
        
        // Strip newline
        char *newline = strchr(line, '\n');
        if (newline) *newline = '\0';
        
        // Parse key=value
        char *eq = strchr(line, '=');
        if (!eq) continue;
        
        *eq = '\0';
        char *key = line;
        char *value = eq + 1;
        
        if (strcmp(key, "JSCC_HOST") == 0) {
            strncpy(host, value, host_size - 1);
            host[host_size - 1] = '\0';
        } else if (strcmp(key, "JSCC_PORT") == 0) {
            *port = atoi(value);
        } else if (strcmp(key, "JSCC_SCHEME") == 0) {
            strncpy(scheme, value, scheme_size - 1);
            scheme[scheme_size - 1] = '\0';
        }
    }
    
    fclose(f);
}

int main(int argc, char *argv[]) {
    char scheme[16] = DEFAULT_SCHEME;
    char host[256] = DEFAULT_HOST;
    int port = DEFAULT_PORT;
    
    // Load defaults from .env
    load_env(scheme, sizeof(scheme), host, sizeof(host), &port);
    
    // Override with CLI arguments
    if (argc >= 2) {
        strncpy(host, argv[1], sizeof(host) - 1);
        host[sizeof(host) - 1] = '\0';
    }
    if (argc >= 3) {
        port = atoi(argv[2]);
    }
    if (argc >= 4) {
        strncpy(scheme, argv[3], sizeof(scheme) - 1);
        scheme[sizeof(scheme) - 1] = '\0';
    }
    
    printf("============================================\n");
    printf("   Deep JSCC Server API Test (C)\n");
    printf("   Target: %s://%s:%d\n", scheme, host, port);
    printf("============================================\n");
    
    // Init libcurl
    curl_global_init(CURL_GLOBAL_ALL);
    
    ensure_tmp_dir();
    
    // Health check
    if (test_health(scheme, host, port) < 0) {
        fprintf(stderr, "[ERROR] Server unavailable, aborting\n");
        curl_global_cleanup();
        return 1;
    }
    
    // Encode test
    char *symbols_data = NULL;
    size_t symbols_size = 0;
    if (test_encode(scheme, host, port, &symbols_data, &symbols_size) < 0) {
        fprintf(stderr, "[ERROR] Encode test failed\n");
        curl_global_cleanup();
        return 1;
    }
    
    // Decode test
    if (test_decode(scheme, host, port, symbols_data, symbols_size) < 0) {
        fprintf(stderr, "[ERROR] Decode test failed\n");
        free(symbols_data);
        curl_global_cleanup();
        return 1;
    }
    
    free(symbols_data);
    
    printf("\n============================================\n");
    printf("   Test complete\n");
    printf("   Outputs saved in %s/\n", TMP_DIR);
    printf("============================================\n");
    
    curl_global_cleanup();
    return 0;
}
