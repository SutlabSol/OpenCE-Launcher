/*
SPV3_CONTENT_UPDATE.C

Manifest-driven incremental content updater for SPV3.4 via GitHub Releases.
Uses existing OpenCE primitives: update_download(), server_json, sha256,
p2p_ed25519_verify(), and spv3_inflate_raw_cb().
*/

#include "spv3_content_update.h"

#include "p2p_internal.h"
#include "server_json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
	SPV3_CU_MAX_FILES = 256,
	SPV3_CU_MAX_CACHE_ENTRIES = 512,
	SPV3_CU_MAX_CHECK_BYTES = 1048576,
	SPV3_CU_MAX_SIG_BYTES = 1024,
	SPV3_CU_HASH_CHUNK = 65536
};

static const unsigned long long SPV3_CU_MAX_FILE_BYTES = (2ULL * 1024ULL * 1024ULL * 1024ULL);

/* ---------- Pure validation & Ed25519 signature verification */

static int cu_is_hex(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int cu_hex_val(char c)
{
	if (c >= '0' && c <= '9') return (int)(c - '0');
	if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
	if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
	return -1;
}

static int cu_is_safe_token_char(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		(c >= '0' && c <= '9') || c == '.' || c == '_' || c == '+' || c == '-';
}

static int cu_stricmp(const char *a, const char *b)
{
	unsigned char ca, cb;

	while (*a && *b)
	{
		ca = (unsigned char)tolower((unsigned char)*a);
		cb = (unsigned char)tolower((unsigned char)*b);
		if (ca != cb)
			return (int)ca - (int)cb;
		a++;
		b++;
	}
	return (int)(unsigned char)tolower((unsigned char)*a) -
		(int)(unsigned char)tolower((unsigned char)*b);
}

static int cu_ends_with_ci(const char *s, const char *suffix)
{
	size_t sl = strlen(s);
	size_t xl = strlen(suffix);

	if (sl < xl)
		return 0;
	return cu_stricmp(s + (sl - xl), suffix) == 0;
}

int spv3_content_repo_valid(const char *repo)
{
	const char *slash;
	const char *p;
	size_t len;

	if (!repo || !repo[0])
		return 0;
	len = strlen(repo);
	if (len < 3 || len >= 128)
		return 0;
	slash = strchr(repo, '/');
	if (!slash || slash == repo || !slash[1] || strchr(slash + 1, '/') != NULL)
		return 0;
	if (strstr(repo, "..") != NULL)
		return 0;
	for (p = repo; *p; p++)
	{
		if (*p == '/')
			continue;
		if (!cu_is_safe_token_char(*p))
			return 0;
	}
	return 1;
}

int spv3_content_tag_valid(const char *tag)
{
	const char *p;
	size_t len;

	if (!tag || !tag[0])
		return 0;
	len = strlen(tag);
	if (len >= 64 || tag[0] == '.')
		return 0;
	if (strstr(tag, "..") != NULL)
		return 0;
	for (p = tag; *p; p++)
	{
		if (!cu_is_safe_token_char(*p))
			return 0;
	}
	return 1;
}

int spv3_content_asset_valid(const char *asset)
{
	const char *p;
	size_t len;

	if (!asset || !asset[0])
		return 0;
	len = strlen(asset);
	if (len >= 160 || asset[0] == '.')
		return 0;
	if (strstr(asset, "..") != NULL)
		return 0;
	for (p = asset; *p; p++)
	{
		if (!cu_is_safe_token_char(*p))
			return 0;
	}
	return 1;
}

int spv3_content_rel_path_valid(const char *rel)
{
	const char *p;
	const char *seg_start;
	const char *last_seg;
	size_t len;

	if (!rel || !rel[0])
		return 0;
	len = strlen(rel);
	if (len >= 160 || rel[0] == '/' || rel[len - 1] == '/')
		return 0;
	seg_start = rel;
	last_seg = rel;
	for (p = rel; ; p++)
	{
		if (*p == '/' || *p == '\0')
		{
			size_t seg_len = (size_t)(p - seg_start);
			if (seg_len == 0)
				return 0;
			if (seg_len == 1 && seg_start[0] == '.')
				return 0;
			if (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.')
				return 0;
			last_seg = seg_start;
			if (*p == '\0')
				break;
			seg_start = p + 1;
		}
		else if (!cu_is_safe_token_char(*p))
		{
			return 0;
		}
	}
	if (!cu_stricmp(rel, "spv34_hashes.txt") ||
		!cu_stricmp(rel, "spv34_installed.txt") ||
		!cu_stricmp(rel, "spv34_content_rev.txt") ||
		cu_ends_with_ci(rel, ".part") ||
		strncmp(last_seg, ".spv3_update_", 13) == 0)
	{
		return 0;
	}
	return 1;
}

int spv3_content_pubkey_parse(const char *text, unsigned char out_key[32])
{
	int i;

	if (!text || !out_key)
		return 0;
	if (strncmp(text, "ed25519:", 8) != 0)
		return 0;
	text += 8;
	if (strlen(text) != 64)
		return 0;
	for (i = 0; i < 32; i++)
	{
		int hi = cu_hex_val(text[i * 2]);
		int lo = cu_hex_val(text[i * 2 + 1]);
		if (hi < 0 || lo < 0)
			return 0;
		out_key[i] = (unsigned char)((hi << 4) | lo);
	}
	return 1;
}

int spv3_content_sig_parse(const char *text, unsigned char out_sig[64])
{
	char trimmed[256];
	size_t n;
	int decoded;

	if (!text || !out_sig)
		return 0;
	while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n')
		text++;
	if (strncmp(text, "ed25519=", 8) != 0)
		return 0;
	text += 8;
	n = strcspn(text, " \t\r\n");
	if (n == 0 || n >= sizeof(trimmed))
		return 0;
	memcpy(trimmed, text, n);
	trimmed[n] = '\0';
	decoded = server_base64_decode(trimmed, out_sig, 64);
	return decoded == 64;
}

int spv3_content_verify_manifest(
	const char *json,
	unsigned long json_len,
	const char *sig_text,
	const unsigned char pubkey[32])
{
	unsigned char sig[64];

	if (!json || json_len == 0 || json_len > SPV3_CU_MAX_CHECK_BYTES || !sig_text || !pubkey)
		return 0;
	if (!spv3_content_sig_parse(sig_text, sig))
		return 0;
	return p2p_ed25519_verify(pubkey, json, (int)json_len, sig) != 0;
}

#if defined(HALO_ANDROID) || defined(HALO_WEB)

int spv3_content_is_configured(void) { return 0; }
int spv3_content_check_start(const char *data_root) { (void)data_root; return 0; }
int spv3_content_apply_start(void) { return 0; }
void spv3_content_poll(struct spv3_content_update_status *out)
{
	if (out)
		memset(out, 0, sizeof(*out));
}
void spv3_content_cancel(void) {}
void spv3_content_reset(void) {}

#else

#include "launchpad_bridge.h"
#ifdef SPV3_CONTENT_UPDATE_STANDALONE_TEST
FILE *platform_fopen64(const char *host_path, const char *mode);
const char *config_string(const char *key);
#else
#include "platform.h"
#include "port_config.h"
#endif
#include "posix.h"
#include "sha256.h"
#include "spv3_inflate.h"
#include "update.h"

#include <pthread.h>

enum
{
	SPV3_CU_ENC_RAW = 0,
	SPV3_CU_ENC_DEFLATE = 1
};

struct spv3_cu_entry
{
	char rel_path[160];
	char asset[160];
	char sha256_hex[65];
	unsigned long long size;
	unsigned char encoding;
	unsigned char needs_update;
};

struct spv3_cu_plan
{
	char repo[128];
	char spv3_dir[512];
	char tag_name[64];
	char revision[64];
	unsigned char pubkey[32];
	int file_count;
	int update_count;
	unsigned long long update_bytes;
	struct spv3_cu_entry files[SPV3_CU_MAX_FILES];
};

struct spv3_cu_cache_entry
{
	unsigned long long size;
	unsigned long mtime;
	char sha256_hex[65];
	char rel_path[160];
};

struct spv3_cu_cache
{
	int count;
	struct spv3_cu_cache_entry items[SPV3_CU_MAX_CACHE_ENTRIES];
};

static struct
{
	pthread_mutex_t lock;
	int thread_running;
	volatile long cancel_requested;
	struct spv3_content_update_status status;
	struct spv3_cu_plan plan;
} cu_job = { .lock = PTHREAD_MUTEX_INITIALIZER };

static int cu_is_cancelled(void)
{
	int c;
	pthread_mutex_lock(&cu_job.lock);
	c = cu_job.cancel_requested != 0;
	pthread_mutex_unlock(&cu_job.lock);
	return c;
}

static int cu_sha256_hex_valid(const char *s)
{
	int i;

	if (!s || strlen(s) != 64)
		return 0;
	for (i = 0; i < 64; i++)
	{
		if (!cu_is_hex(s[i]))
			return 0;
	}
	return 1;
}

static void cu_digest_to_hex(const unsigned char digest[32], char out_hex[65])
{
	static const char hex[] = "0123456789abcdef";
	int i;

	for (i = 0; i < 32; i++)
	{
		out_hex[i * 2] = hex[(digest[i] >> 4) & 0xFU];
		out_hex[i * 2 + 1] = hex[digest[i] & 0xFU];
	}
	out_hex[64] = '\0';
}

static int cu_hex_equal_ci(const char *a, const char *b)
{
	return cu_stricmp(a, b) == 0;
}

static void cu_normalize_slashes(char *s)
{
	size_t i;

	for (i = 0; s[i]; i++)
	{
		if (s[i] == '\\')
			s[i] = '/';
	}
}

static void cu_ensure_dir_tree(const char *dir)
{
	char partial[512];
	struct posix_file_information info;
	size_t i;

	if (!dir || !dir[0] || strlen(dir) >= sizeof(partial))
		return;
	snprintf(partial, sizeof(partial), "%s", dir);
	cu_normalize_slashes(partial);
	for (i = 1; partial[i]; i++)
	{
		if (partial[i] == '/' && partial[i - 1] != ':')
		{
			partial[i] = '\0';
			if (posix_stat(partial, &info) != 0)
				posix_make_directory(partial);
			partial[i] = '/';
		}
	}
	if (posix_stat(partial, &info) != 0)
		posix_make_directory(partial);
}

static void cu_ensure_parent_dir(const char *file_path)
{
	char parent[512];
	char *sep;

	if (!file_path || strlen(file_path) >= sizeof(parent))
		return;
	snprintf(parent, sizeof(parent), "%s", file_path);
	cu_normalize_slashes(parent);
	sep = strrchr(parent, '/');
	if (sep && sep > parent)
	{
		*sep = '\0';
		cu_ensure_dir_tree(parent);
	}
}

static int cu_stat_file(const char *path, unsigned long long *out_size, unsigned long *out_mtime)
{
	struct posix_file_information info;

	if (out_size) *out_size = 0;
	if (out_mtime) *out_mtime = 0;
	if (!path || !path[0])
		return 0;
	if (posix_stat(path, &info) != 0 || (info.flags & _posix_file_is_directory))
		return 0;
	if (out_size)
		*out_size = ((unsigned long long)info.size_high << 32) | (unsigned long long)info.size_low;
	if (out_mtime)
		*out_mtime = (unsigned long)info.modification_seconds;
	return 1;
}

static char *cu_read_entire_file(const char *path, unsigned long max_bytes, unsigned long *out_len)
{
	FILE *f;
	unsigned long long sz64 = 0;
	unsigned long sz;
	char *buf;
	size_t got;

	if (out_len) *out_len = 0;
	if (!cu_stat_file(path, &sz64, NULL) || sz64 == 0 || sz64 > (unsigned long long)max_bytes)
		return NULL;
	sz = (unsigned long)sz64;
	f = platform_fopen64(path, "rb");
	if (!f)
		return NULL;
	buf = (char *)malloc((size_t)sz + 1);
	if (!buf)
	{
		fclose(f);
		return NULL;
	}
	got = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	if (got != (size_t)sz)
	{
		free(buf);
		return NULL;
	}
	buf[sz] = '\0';
	if (out_len) *out_len = sz;
	return buf;
}

static int cu_hash_file(const char *path, char out_hex[65], unsigned long long *out_size)
{
	FILE *f;
	unsigned char *buf;
	struct sha256 ctx;
	unsigned char digest[32];
	unsigned long long total = 0;

	if (out_size) *out_size = 0;
	f = platform_fopen64(path, "rb");
	if (!f)
		return 0;
	buf = (unsigned char *)malloc(SPV3_CU_HASH_CHUNK);
	if (!buf)
	{
		fclose(f);
		return 0;
	}
	sha256_begin(&ctx);
	for (;;)
	{
		size_t got;
		if (cu_is_cancelled())
		{
			free(buf);
			fclose(f);
			return 0;
		}
		got = fread(buf, 1, SPV3_CU_HASH_CHUNK, f);
		if (got == 0)
			break;
		sha256_add(&ctx, buf, (int)got);
		total += (unsigned long long)got;
	}
	if (ferror(f))
	{
		free(buf);
		fclose(f);
		return 0;
	}
	free(buf);
	fclose(f);
	sha256_end(&ctx, digest);
	cu_digest_to_hex(digest, out_hex);
	if (out_size) *out_size = total;
	return 1;
}

static void cu_cache_load(const char *spv3_dir, struct spv3_cu_cache *cache)
{
	char path[560];
	FILE *f;
	char line[320];

	memset(cache, 0, sizeof(*cache));
	if (snprintf(path, sizeof(path), "%s/spv34_hashes.txt", spv3_dir) >= (int)sizeof(path))
		return;
	f = platform_fopen64(path, "r");
	if (!f)
		return;
	while (fgets(line, (int)sizeof(line), f) && cache->count < SPV3_CU_MAX_CACHE_ENTRIES)
	{
		unsigned long long sz = 0;
		unsigned long mt = 0;
		char sha[65];
		char rel[160];
		size_t rlen;

		if (sscanf(line, "%llu %lu %64s %159[^\r\n]", &sz, &mt, sha, rel) == 4 &&
			cu_sha256_hex_valid(sha) && spv3_content_rel_path_valid(rel))
		{
			rlen = strlen(rel);
			while (rlen > 0 && (rel[rlen - 1] == '\r' || rel[rlen - 1] == '\n' || rel[rlen - 1] == ' '))
				rel[--rlen] = '\0';
			cache->items[cache->count].size = sz;
			cache->items[cache->count].mtime = mt;
			snprintf(cache->items[cache->count].sha256_hex, 65, "%s", sha);
			snprintf(cache->items[cache->count].rel_path, 160, "%s", rel);
			cache->count++;
		}
	}
	fclose(f);
}

static void cu_cache_save(const char *spv3_dir, const struct spv3_cu_cache *cache)
{
	char path[560], part[576], old[576];
	FILE *f;
	int i;

	if (snprintf(path, sizeof(path), "%s/spv34_hashes.txt", spv3_dir) >= (int)sizeof(path) ||
		snprintf(part, sizeof(part), "%s.part", path) >= (int)sizeof(part) ||
		snprintf(old, sizeof(old), "%s.old", path) >= (int)sizeof(old))
		return;
	f = platform_fopen64(part, "w");
	if (!f)
		return;
	for (i = 0; i < cache->count; i++)
	{
		fprintf(f, "%llu %lu %s %s\n",
			cache->items[i].size,
			cache->items[i].mtime,
			cache->items[i].sha256_hex,
			cache->items[i].rel_path);
	}
	if (fclose(f) == 0 && update_replace_file(path, part, old, 0))
		update_delete_file(old);
	else
		update_delete_file(part);
}

static const struct spv3_cu_cache_entry *cu_cache_find(const struct spv3_cu_cache *cache, const char *rel)
{
	int i;

	for (i = 0; i < cache->count; i++)
	{
		if (cu_stricmp(cache->items[i].rel_path, rel) == 0)
			return &cache->items[i];
	}
	return NULL;
}

static void cu_cache_set(struct spv3_cu_cache *cache, const char *rel,
	unsigned long long size, unsigned long mtime, const char sha[65])
{
	int i;

	for (i = 0; i < cache->count; i++)
	{
		if (cu_stricmp(cache->items[i].rel_path, rel) == 0)
		{
			cache->items[i].size = size;
			cache->items[i].mtime = mtime;
			snprintf(cache->items[i].sha256_hex, 65, "%s", sha);
			return;
		}
	}
	if (cache->count < SPV3_CU_MAX_CACHE_ENTRIES)
	{
		i = cache->count++;
		cache->items[i].size = size;
		cache->items[i].mtime = mtime;
		snprintf(cache->items[i].sha256_hex, 65, "%s", sha);
		snprintf(cache->items[i].rel_path, 160, "%s", rel);
	}
}

static int cu_parse_release_tag(const char *json, unsigned long len, char out_tag[64])
{
	struct server_json_document doc;
	int ok = 0;

	out_tag[0] = '\0';
	if (!server_json_parse(&doc, json, (int)len, 24))
		return 0;
	if (server_json_get_string(&doc, server_json_member(&doc, 0, "tag_name"), out_tag, 64) &&
		spv3_content_tag_valid(out_tag))
	{
		ok = 1;
	}
	else
	{
		out_tag[0] = '\0';
	}
	server_json_document_free(&doc);
	return ok;
}

static int cu_parse_manifest(const char *json, unsigned long len, struct spv3_cu_plan *plan,
	char *error, size_t error_size)
{
	struct server_json_document doc;
	double schema_num = 0.0;
	int files_tok, i;

	if (!server_json_parse_tokens(&doc, json, (int)len, 16, 8192))
	{
		snprintf(error, error_size, "Invalid manifest.json");
		return 0;
	}
	if (!server_json_get_number(&doc, server_json_member(&doc, 0, "schema"), &schema_num) ||
		schema_num != 1.0)
	{
		server_json_document_free(&doc);
		snprintf(error, error_size, "Unsupported manifest schema");
		return 0;
	}
	if (!server_json_get_string(&doc, server_json_member(&doc, 0, "revision"),
			plan->revision, (int)sizeof(plan->revision)) ||
		!spv3_content_tag_valid(plan->revision))
	{
		server_json_document_free(&doc);
		snprintf(error, error_size, "Invalid manifest revision");
		return 0;
	}
	files_tok = server_json_member(&doc, 0, "files");
	if (files_tok < 0 || doc.tokens[files_tok].type != _server_json_array)
	{
		server_json_document_free(&doc);
		snprintf(error, error_size, "Manifest missing files array");
		return 0;
	}
	plan->file_count = 0;
	for (i = 0; ; i++)
	{
		int item = server_json_element(&doc, files_tok, i);
		struct spv3_cu_entry *e;
		double sz_num = 0.0;
		char enc[32];

		if (item < 0)
			break;
		if (plan->file_count >= SPV3_CU_MAX_FILES)
		{
			server_json_document_free(&doc);
			snprintf(error, error_size, "Too many files in manifest");
			return 0;
		}
		e = &plan->files[plan->file_count];
		memset(e, 0, sizeof(*e));
		if (!server_json_get_string(&doc, server_json_member(&doc, item, "path"),
				e->rel_path, (int)sizeof(e->rel_path)) ||
			!spv3_content_rel_path_valid(e->rel_path))
		{
			server_json_document_free(&doc);
			snprintf(error, error_size, "Manifest contains unsafe file path");
			return 0;
		}
		if (!server_json_get_string(&doc, server_json_member(&doc, item, "asset"),
				e->asset, (int)sizeof(e->asset)) ||
			!spv3_content_asset_valid(e->asset))
		{
			server_json_document_free(&doc);
			snprintf(error, error_size, "Manifest contains unsafe asset name");
			return 0;
		}
		if (!server_json_get_string(&doc, server_json_member(&doc, item, "sha256"),
				e->sha256_hex, (int)sizeof(e->sha256_hex)) ||
			!cu_sha256_hex_valid(e->sha256_hex))
		{
			server_json_document_free(&doc);
			snprintf(error, error_size, "Manifest contains invalid SHA-256");
			return 0;
		}
		if (!server_json_get_number(&doc, server_json_member(&doc, item, "size"), &sz_num) ||
			sz_num < 0.0 || sz_num > (double)SPV3_CU_MAX_FILE_BYTES)
		{
			server_json_document_free(&doc);
			snprintf(error, error_size, "Manifest contains invalid file size");
			return 0;
		}
		e->size = (unsigned long long)(sz_num + 0.5);
		enc[0] = '\0';
		if (server_json_member(&doc, item, "encoding") >= 0)
		{
			if (!server_json_get_string(&doc, server_json_member(&doc, item, "encoding"), enc, (int)sizeof(enc)))
			{
				server_json_document_free(&doc);
				snprintf(error, error_size, "Invalid encoding value");
				return 0;
			}
			if (strcmp(enc, "raw") == 0)
				e->encoding = SPV3_CU_ENC_RAW;
			else if (strcmp(enc, "deflate") == 0)
				e->encoding = SPV3_CU_ENC_DEFLATE;
			else
			{
				server_json_document_free(&doc);
				snprintf(error, error_size, "Unsupported asset encoding");
				return 0;
			}
		}
		else
		{
			e->encoding = SPV3_CU_ENC_RAW;
		}
		plan->file_count++;
	}
	server_json_document_free(&doc);
	return 1;
}

static void cu_build_asset_url(const struct spv3_cu_plan *plan, const char *asset,
	char *out_url, size_t cap)
{
	snprintf(out_url, cap, "https://github.com/%s/releases/download/%s/%s",
		plan->repo, plan->tag_name, asset);
}

static void cu_set_error(const char *msg)
{
	pthread_mutex_lock(&cu_job.lock);
	cu_job.status.state = SPV3_UPDATE_ERROR;
	snprintf(cu_job.status.error_message, sizeof(cu_job.status.error_message), "%s", msg);
	cu_job.thread_running = 0;
	pthread_mutex_unlock(&cu_job.lock);
}

static void *cu_check_thread(void *param)
{
	struct spv3_cu_plan *plan;
	struct spv3_cu_cache *cache = NULL;
	char rel_path[560], man_path[560], sig_path[560];
	char url[512], err[256];
	char *rel_json = NULL, *man_json = NULL, *sig_txt = NULL;
	unsigned long rel_len = 0, man_len = 0, sig_len = 0;
	int i, cache_dirty = 0;
	(void)param;

	plan = (struct spv3_cu_plan *)malloc(sizeof(*plan));
	cache = (struct spv3_cu_cache *)malloc(sizeof(*cache));
	if (!plan || !cache)
	{
		free(plan);
		free(cache);
		cu_set_error("Out of memory checking updates");
		return NULL;
	}
	pthread_mutex_lock(&cu_job.lock);
	*plan = cu_job.plan;
	pthread_mutex_unlock(&cu_job.lock);

	snprintf(rel_path, sizeof(rel_path), "%s/.spv3_update_release.json", plan->spv3_dir);
	snprintf(man_path, sizeof(man_path), "%s/.spv3_update_manifest.json", plan->spv3_dir);
	snprintf(sig_path, sizeof(sig_path), "%s/.spv3_update_manifest.sig", plan->spv3_dir);
	err[0] = '\0';

	snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/latest", plan->repo);
	if (!update_download(url, rel_path, SPV3_CU_MAX_CHECK_BYTES, NULL, NULL, err, (int)sizeof(err)))
	{
		snprintf(url, sizeof(url), "Update check failed: %.200s", err[0] ? err : "network error");
		goto fail;
	}
	rel_json = cu_read_entire_file(rel_path, SPV3_CU_MAX_CHECK_BYTES, &rel_len);
	update_delete_file(rel_path);
	if (!rel_json || !cu_parse_release_tag(rel_json, rel_len, plan->tag_name))
	{
		snprintf(url, sizeof(url), "Invalid release metadata from GitHub");
		goto fail;
	}
	free(rel_json);
	rel_json = NULL;

	if (cu_is_cancelled())
		goto cancelled;

	cu_build_asset_url(plan, "manifest.json", url, sizeof(url));
	if (!update_download(url, man_path, SPV3_CU_MAX_CHECK_BYTES, NULL, NULL, err, (int)sizeof(err)))
	{
		snprintf(url, sizeof(url), "Failed downloading manifest.json: %.190s", err[0] ? err : "network error");
		goto fail;
	}
	cu_build_asset_url(plan, "manifest.json.sig", url, sizeof(url));
	if (!update_download(url, sig_path, SPV3_CU_MAX_SIG_BYTES, NULL, NULL, err, (int)sizeof(err)))
	{
		snprintf(url, sizeof(url), "Failed downloading manifest.json.sig: %.186s", err[0] ? err : "network error");
		goto fail;
	}
	man_json = cu_read_entire_file(man_path, SPV3_CU_MAX_CHECK_BYTES, &man_len);
	sig_txt = cu_read_entire_file(sig_path, SPV3_CU_MAX_SIG_BYTES, &sig_len);
	update_delete_file(man_path);
	update_delete_file(sig_path);
	if (!man_json || !sig_txt || !spv3_content_verify_manifest(man_json, man_len, sig_txt, plan->pubkey))
	{
		snprintf(url, sizeof(url), "Manifest signature verification failed");
		goto fail;
	}
	if (!cu_parse_manifest(man_json, man_len, plan, err, sizeof(err)))
	{
		snprintf(url, sizeof(url), "%s", err[0] ? err : "Invalid manifest");
		goto fail;
	}
	free(man_json); man_json = NULL;
	free(sig_txt); sig_txt = NULL;

	cu_cache_load(plan->spv3_dir, cache);
	plan->update_count = 0;
	plan->update_bytes = 0;
	for (i = 0; i < plan->file_count; i++)
	{
		struct spv3_cu_entry *e = &plan->files[i];
		char full_path[720];
		unsigned long long disk_sz = 0;
		unsigned long disk_mt = 0;
		const struct spv3_cu_cache_entry *ce;

		if (cu_is_cancelled())
			goto cancelled;
		snprintf(full_path, sizeof(full_path), "%s/%s", plan->spv3_dir, e->rel_path);
		if (!cu_stat_file(full_path, &disk_sz, &disk_mt) || disk_sz != e->size)
		{
			e->needs_update = 1;
			plan->update_count++;
			plan->update_bytes += e->size;
			continue;
		}
		ce = cu_cache_find(cache, e->rel_path);
		if (ce && ce->size == disk_sz && ce->mtime == disk_mt &&
			cu_hex_equal_ci(ce->sha256_hex, e->sha256_hex))
		{
			e->needs_update = 0;
			continue;
		}
		{
			char actual_hex[65];
			unsigned long long hashed_sz = 0;
			if (!cu_hash_file(full_path, actual_hex, &hashed_sz))
			{
				if (cu_is_cancelled())
					goto cancelled;
				e->needs_update = 1;
				plan->update_count++;
				plan->update_bytes += e->size;
			}
			else
			{
				cu_cache_set(cache, e->rel_path, hashed_sz, disk_mt, actual_hex);
				cache_dirty = 1;
				if (!cu_hex_equal_ci(actual_hex, e->sha256_hex))
				{
					e->needs_update = 1;
					plan->update_count++;
					plan->update_bytes += e->size;
				}
			}
		}
	}
	if (cache_dirty)
		cu_cache_save(plan->spv3_dir, cache);

	pthread_mutex_lock(&cu_job.lock);
	cu_job.plan = *plan;
	snprintf(cu_job.status.tag_name, sizeof(cu_job.status.tag_name), "%s", plan->tag_name);
	snprintf(cu_job.status.revision, sizeof(cu_job.status.revision), "%s", plan->revision);
	cu_job.status.files_total = plan->file_count;
	cu_job.status.files_to_update = plan->update_count;
	cu_job.status.files_done = 0;
	cu_job.status.bytes_total = plan->update_bytes;
	cu_job.status.bytes_done = 0;
	cu_job.status.current_file[0] = '\0';
	cu_job.status.error_message[0] = '\0';
	if (plan->update_count > 0)
	{
		cu_job.status.state = SPV3_UPDATE_AVAILABLE;
		snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status),
			"%d file(s) need update (%s)", plan->update_count, plan->revision);
	}
	else
	{
		cu_job.status.state = SPV3_UPDATE_UP_TO_DATE;
		snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status),
			"Up to date (%s)", plan->revision);
	}
	cu_job.thread_running = 0;
	pthread_mutex_unlock(&cu_job.lock);

	free(plan);
	free(cache);
	return NULL;

cancelled:
	update_delete_file(rel_path);
	update_delete_file(man_path);
	update_delete_file(sig_path);
	free(rel_json);
	free(man_json);
	free(sig_txt);
	free(plan);
	free(cache);
	pthread_mutex_lock(&cu_job.lock);
	cu_job.status.state = SPV3_UPDATE_CANCELLED;
	snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status), "Update check cancelled");
	cu_job.thread_running = 0;
	pthread_mutex_unlock(&cu_job.lock);
	return NULL;

fail:
	update_delete_file(rel_path);
	update_delete_file(man_path);
	update_delete_file(sig_path);
	free(rel_json);
	free(man_json);
	free(sig_txt);
	free(plan);
	free(cache);
	cu_set_error(url);
	return NULL;
}

struct cu_inflate_ctx
{
	FILE *in;
	FILE *out;
	struct sha256 sha;
	unsigned long long written;
	unsigned long long expected;
};

static int cu_inflate_read(void *vctx, void *buf, unsigned long cap, unsigned long *out_read)
{
	struct cu_inflate_ctx *c = (struct cu_inflate_ctx *)vctx;
	size_t got;

	if (cu_is_cancelled())
		return 0;
	got = fread(buf, 1, (size_t)cap, c->in);
	if (got == 0 && ferror(c->in))
		return 0;
	*out_read = (unsigned long)got;
	return 1;
}

static int cu_inflate_write(void *vctx, const void *buf, unsigned long len)
{
	struct cu_inflate_ctx *c = (struct cu_inflate_ctx *)vctx;

	if (cu_is_cancelled())
		return 0;
	if ((unsigned long long)len > c->expected - c->written)
		return 0;
	if (fwrite(buf, 1, (size_t)len, c->out) != (size_t)len)
		return 0;
	sha256_add(&c->sha, buf, (int)len);
	c->written += (unsigned long long)len;
	return 1;
}

struct cu_dl_prog
{
	unsigned long long base_done;
};

static void cu_download_progress(void *vctx, unsigned long long received, unsigned long long total)
{
	struct cu_dl_prog *dp = (struct cu_dl_prog *)vctx;

	pthread_mutex_lock(&cu_job.lock);
	cu_job.status.file_bytes_done = received;
	if (total > 0)
		cu_job.status.file_bytes_total = total;
	cu_job.status.bytes_done = dp->base_done + received;
	pthread_mutex_unlock(&cu_job.lock);
}

static void cu_write_revision_stamp(const char *spv3_dir, const char *revision)
{
	char path[560], part[576], old[576];
	FILE *f;

	if (snprintf(path, sizeof(path), "%s/spv34_content_rev.txt", spv3_dir) >= (int)sizeof(path) ||
		snprintf(part, sizeof(part), "%s.part", path) >= (int)sizeof(part) ||
		snprintf(old, sizeof(old), "%s.old", path) >= (int)sizeof(old))
		return;
	f = platform_fopen64(part, "w");
	if (!f)
		return;
	fprintf(f, "%s\n", revision);
	if (fclose(f) == 0 && update_replace_file(path, part, old, 0))
		update_delete_file(old);
	else
		update_delete_file(part);
}

static void *cu_apply_thread(void *param)
{
	struct spv3_cu_plan *plan;
	struct spv3_cu_cache *cache;
	unsigned long long completed_bytes = 0;
	char err_msg[256];
	int i;
	(void)param;

	plan = (struct spv3_cu_plan *)malloc(sizeof(*plan));
	cache = (struct spv3_cu_cache *)malloc(sizeof(*cache));
	if (!plan || !cache)
	{
		free(plan);
		free(cache);
		cu_set_error("Out of memory applying updates");
		return NULL;
	}
	pthread_mutex_lock(&cu_job.lock);
	*plan = cu_job.plan;
	pthread_mutex_unlock(&cu_job.lock);

	cu_cache_load(plan->spv3_dir, cache);
	err_msg[0] = '\0';

	for (i = 0; i < plan->file_count; i++)
	{
		const struct spv3_cu_entry *e = &plan->files[i];
		char dst[720], dl_part[740], final_part[740], old_bak[740];
		char url[512], dl_err[256], actual_hex[65];
		unsigned long long actual_sz = 0;
		unsigned long disk_mt = 0;
		struct cu_dl_prog dp;

		if (!e->needs_update)
			continue;
		if (cu_is_cancelled())
			goto cancelled;

		if (snprintf(dst, sizeof(dst), "%s/%s", plan->spv3_dir, e->rel_path) >= (int)sizeof(dst) ||
			snprintf(dl_part, sizeof(dl_part), "%s.dl.part", dst) >= (int)sizeof(dl_part) ||
			snprintf(final_part, sizeof(final_part), "%s.part", dst) >= (int)sizeof(final_part) ||
			snprintf(old_bak, sizeof(old_bak), "%s.old", dst) >= (int)sizeof(old_bak))
		{
			snprintf(err_msg, sizeof(err_msg), "Path too long for %s", e->rel_path);
			goto fail;
		}
		cu_ensure_parent_dir(dst);
		update_delete_file(dl_part);
		update_delete_file(final_part);

		pthread_mutex_lock(&cu_job.lock);
		snprintf(cu_job.status.current_file, sizeof(cu_job.status.current_file), "%s", e->rel_path);
		snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status), "Downloading...");
		cu_job.status.file_bytes_done = 0;
		cu_job.status.file_bytes_total = e->size;
		pthread_mutex_unlock(&cu_job.lock);

		dp.base_done = completed_bytes;
		dl_err[0] = '\0';
		cu_build_asset_url(plan, e->asset, url, sizeof(url));
		if (!update_download(url, dl_part, SPV3_CU_MAX_FILE_BYTES, cu_download_progress,
				&dp, dl_err, (int)sizeof(dl_err)))
		{
			update_delete_file(dl_part);
			if (cu_is_cancelled())
				goto cancelled;
			snprintf(err_msg, sizeof(err_msg), "Download failed for %s: %.160s",
				e->rel_path, dl_err[0] ? dl_err : "network error");
			goto fail;
		}
		if (cu_is_cancelled())
		{
			update_delete_file(dl_part);
			goto cancelled;
		}

		pthread_mutex_lock(&cu_job.lock);
		snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status), "Verifying SHA-256...");
		pthread_mutex_unlock(&cu_job.lock);

		if (e->encoding == SPV3_CU_ENC_DEFLATE)
		{
			struct cu_inflate_ctx ic;
			unsigned char digest[32];
			int ok, out_rc;

			memset(&ic, 0, sizeof(ic));
			ic.expected = e->size;
			ic.in = platform_fopen64(dl_part, "rb");
			ic.out = platform_fopen64(final_part, "wb");
			if (!ic.in || !ic.out)
			{
				if (ic.in) fclose(ic.in);
				if (ic.out) fclose(ic.out);
				update_delete_file(dl_part);
				update_delete_file(final_part);
				snprintf(err_msg, sizeof(err_msg), "Failed opening temp files for %s", e->rel_path);
				goto fail;
			}
			sha256_begin(&ic.sha);
			ok = spv3_inflate_raw_cb(cu_inflate_read, cu_inflate_write, &ic);
			fclose(ic.in);
			out_rc = fclose(ic.out);
			update_delete_file(dl_part);
			if (!ok || out_rc != 0 || ic.written != e->size)
			{
				update_delete_file(final_part);
				if (cu_is_cancelled())
					goto cancelled;
				snprintf(err_msg, sizeof(err_msg), "Inflate failed for %s", e->rel_path);
				goto fail;
			}
			sha256_end(&ic.sha, digest);
			cu_digest_to_hex(digest, actual_hex);
			actual_sz = ic.written;
		}
		else
		{
			if (!cu_hash_file(dl_part, actual_hex, &actual_sz))
			{
				update_delete_file(dl_part);
				if (cu_is_cancelled())
					goto cancelled;
				snprintf(err_msg, sizeof(err_msg), "Hash failed for %s", e->rel_path);
				goto fail;
			}
			if (actual_sz != e->size)
			{
				update_delete_file(dl_part);
				snprintf(err_msg, sizeof(err_msg), "Size mismatch for %s", e->rel_path);
				goto fail;
			}
			update_delete_file(final_part);
			if (!update_replace_file(final_part, dl_part, old_bak, 0))
			{
				update_delete_file(dl_part);
				update_delete_file(final_part);
				snprintf(err_msg, sizeof(err_msg), "Could not stage %s", e->rel_path);
				goto fail;
			}
			update_delete_file(old_bak);
		}

		if (!cu_hex_equal_ci(actual_hex, e->sha256_hex))
		{
			update_delete_file(final_part);
			snprintf(err_msg, sizeof(err_msg), "SHA-256 mismatch for %s", e->rel_path);
			goto fail;
		}
		if (!update_replace_file(dst, final_part, old_bak, 0))
		{
			update_delete_file(final_part);
			snprintf(err_msg, sizeof(err_msg), "Could not install %s", e->rel_path);
			goto fail;
		}
		update_delete_file(old_bak);

		if (cu_stat_file(dst, &actual_sz, &disk_mt))
			cu_cache_set(cache, e->rel_path, actual_sz, disk_mt, actual_hex);
		completed_bytes += e->size;

		pthread_mutex_lock(&cu_job.lock);
		cu_job.status.files_done++;
		cu_job.status.bytes_done = completed_bytes;
		pthread_mutex_unlock(&cu_job.lock);
	}

	cu_cache_save(plan->spv3_dir, cache);
	cu_write_revision_stamp(plan->spv3_dir, plan->revision);

	pthread_mutex_lock(&cu_job.lock);
	cu_job.status.state = SPV3_UPDATE_DONE;
	cu_job.status.current_file[0] = '\0';
	snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status),
		"Updated to %s (%d file(s))", plan->revision, cu_job.status.files_done);
	cu_job.thread_running = 0;
	pthread_mutex_unlock(&cu_job.lock);

	free(plan);
	free(cache);
	return NULL;

cancelled:
	cu_cache_save(plan->spv3_dir, cache);
	free(plan);
	free(cache);
	pthread_mutex_lock(&cu_job.lock);
	cu_job.status.state = SPV3_UPDATE_CANCELLED;
	snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status), "Update cancelled");
	cu_job.thread_running = 0;
	pthread_mutex_unlock(&cu_job.lock);
	return NULL;

fail:
	cu_cache_save(plan->spv3_dir, cache);
	free(plan);
	free(cache);
	cu_set_error(err_msg[0] ? err_msg : "Update failed");
	return NULL;
}

int spv3_content_is_configured(void)
{
	const char *repo = config_string("spv3.content_repo");
	const char *key = config_string("spv3.content_pubkey");
	unsigned char pub[32];

	return spv3_content_repo_valid(repo) && spv3_content_pubkey_parse(key, pub);
}

int spv3_content_check_start(const char *data_root)
{
	const char *repo;
	const char *key;
	unsigned char pub[32];
	char spv3_dir[512];
	pthread_t thread;

	if (!data_root || !data_root[0])
		return 0;
	repo = config_string("spv3.content_repo");
	key = config_string("spv3.content_pubkey");
	if (!spv3_content_repo_valid(repo) || !spv3_content_pubkey_parse(key, pub))
		return 0;
	memset(spv3_dir, 0, sizeof(spv3_dir));
	if (!platform_has_spv3_maps(data_root, spv3_dir, (int)sizeof(spv3_dir)) || !spv3_dir[0])
		return 0;

	pthread_mutex_lock(&cu_job.lock);
	if (cu_job.thread_running)
	{
		pthread_mutex_unlock(&cu_job.lock);
		return 0;
	}
	cu_job.cancel_requested = 0;
	memset(&cu_job.plan, 0, sizeof(cu_job.plan));
	memset(&cu_job.status, 0, sizeof(cu_job.status));
	snprintf(cu_job.plan.repo, sizeof(cu_job.plan.repo), "%s", repo);
	snprintf(cu_job.plan.spv3_dir, sizeof(cu_job.plan.spv3_dir), "%s", spv3_dir);
	memcpy(cu_job.plan.pubkey, pub, 32);

	cu_job.status.state = SPV3_UPDATE_CHECKING;
	snprintf(cu_job.status.repo, sizeof(cu_job.status.repo), "%s", repo);
	snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status), "Checking %s...", repo);
	cu_job.thread_running = 1;

	if (pthread_create(&thread, NULL, cu_check_thread, NULL) != 0)
	{
		cu_job.thread_running = 0;
		cu_job.status.state = SPV3_UPDATE_ERROR;
		snprintf(cu_job.status.error_message, sizeof(cu_job.status.error_message),
			"Failed to start update check thread");
		pthread_mutex_unlock(&cu_job.lock);
		return 0;
	}
	pthread_detach(thread);
	pthread_mutex_unlock(&cu_job.lock);
	return 1;
}

int spv3_content_apply_start(void)
{
	pthread_t thread;

	pthread_mutex_lock(&cu_job.lock);
	if (cu_job.thread_running || cu_job.status.state != SPV3_UPDATE_AVAILABLE ||
		cu_job.plan.update_count <= 0)
	{
		pthread_mutex_unlock(&cu_job.lock);
		return 0;
	}
	cu_job.cancel_requested = 0;
	cu_job.status.state = SPV3_UPDATE_DOWNLOADING;
	cu_job.status.files_done = 0;
	cu_job.status.bytes_done = 0;
	cu_job.status.file_bytes_done = 0;
	cu_job.status.file_bytes_total = 0;
	cu_job.status.error_message[0] = '\0';
	snprintf(cu_job.status.current_status, sizeof(cu_job.status.current_status), "Starting download...");
	cu_job.thread_running = 1;

	if (pthread_create(&thread, NULL, cu_apply_thread, NULL) != 0)
	{
		cu_job.thread_running = 0;
		cu_job.status.state = SPV3_UPDATE_ERROR;
		snprintf(cu_job.status.error_message, sizeof(cu_job.status.error_message),
			"Failed to start update download thread");
		pthread_mutex_unlock(&cu_job.lock);
		return 0;
	}
	pthread_detach(thread);
	pthread_mutex_unlock(&cu_job.lock);
	return 1;
}

void spv3_content_poll(struct spv3_content_update_status *out)
{
	if (!out)
		return;
	pthread_mutex_lock(&cu_job.lock);
	*out = cu_job.status;
	pthread_mutex_unlock(&cu_job.lock);
}

void spv3_content_cancel(void)
{
	pthread_mutex_lock(&cu_job.lock);
	cu_job.cancel_requested = 1;
	pthread_mutex_unlock(&cu_job.lock);
}

void spv3_content_reset(void)
{
	pthread_mutex_lock(&cu_job.lock);
	if (!cu_job.thread_running)
	{
		memset(&cu_job.plan, 0, sizeof(cu_job.plan));
		memset(&cu_job.status, 0, sizeof(cu_job.status));
		cu_job.status.state = SPV3_UPDATE_IDLE;
	}
	pthread_mutex_unlock(&cu_job.lock);
}

#endif /* !HALO_ANDROID && !HALO_WEB */
