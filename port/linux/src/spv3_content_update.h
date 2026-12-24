/*
SPV3_CONTENT_UPDATE.H

Generic, signed, incremental SPV3.4 content updater backed by GitHub Releases.
Disabled until both spv3.content_repo and spv3.content_pubkey are configured
(config.toml or HALO_SPV3_CONTENT_REPO / HALO_SPV3_CONTENT_KEY).
*/

#ifndef SPV3_CONTENT_UPDATE_H
#define SPV3_CONTENT_UPDATE_H

enum spv3_content_update_state
{
	SPV3_UPDATE_IDLE = 0,
	SPV3_UPDATE_CHECKING,
	SPV3_UPDATE_UP_TO_DATE,
	SPV3_UPDATE_AVAILABLE,
	SPV3_UPDATE_DOWNLOADING,
	SPV3_UPDATE_DONE,
	SPV3_UPDATE_CANCELLED,
	SPV3_UPDATE_ERROR
};

struct spv3_content_update_status
{
	int state;
	char repo[128];
	char tag_name[64];
	char revision[64];
	char current_file[160];
	char current_status[128];
	char error_message[256];
	int files_total;
	int files_to_update;
	int files_done;
	unsigned long long bytes_total;
	unsigned long long bytes_done;
	unsigned long long file_bytes_total;
	unsigned long long file_bytes_done;
};

/* Pure validation & signature helpers (safe to call from tests). */
int spv3_content_repo_valid(const char *repo);
int spv3_content_tag_valid(const char *tag);
int spv3_content_asset_valid(const char *asset);
int spv3_content_rel_path_valid(const char *rel);
int spv3_content_pubkey_parse(const char *text, unsigned char out_key[32]);
int spv3_content_sig_parse(const char *text, unsigned char out_sig[64]);
int spv3_content_verify_manifest(
	const char *json,
	unsigned long json_len,
	const char *sig_text,
	const unsigned char pubkey[32]);

/* Returns 1 when both spv3.content_repo and spv3.content_pubkey are valid. */
int spv3_content_is_configured(void);

/* Starts an async check against the configured GitHub repo's /releases/latest. */
int spv3_content_check_start(const char *data_root);

/* Starts downloading and atomically installing queued files from the last check. */
int spv3_content_apply_start(void);

void spv3_content_poll(struct spv3_content_update_status *out);
void spv3_content_cancel(void);
void spv3_content_reset(void);

#endif /* SPV3_CONTENT_UPDATE_H */
