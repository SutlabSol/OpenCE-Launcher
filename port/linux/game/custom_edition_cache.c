/*
CUSTOM_EDITION_CACHE.C

Halo Custom Edition caches in the native builds' cache file loader
(custom_edition_cache.h). The loader runs only Xbox caches of this build;
without this unit it rejects a Custom Edition cache as "an old version".
OpenSauce caches are refused (cache_file_formats.c), and ".yelo" files are
never looked for.

With the game.custom_edition setting on (the platform then reserves the
Custom Edition tag cache, port/linux/src/xbox_memory.c), a Custom Edition
map is loaded instead: it is read in place rather than copied to the cache
partition, and its tags go to 0x40440000 through cache_file_formats.c, which
also converts what only needs their bytes changed. custom_edition_bitmaps.c
and custom_edition_geometry.c convert the rest with the game's own
functions.
Every read the game makes of the map (structure BSPs, bitmap pixels, sound
samples) is served from the map, bitmaps.map or sounds.map according to
where its offset falls in their combined offset space.
*/

/* ---------- headers */

#include "cseries.h"
#include "errors.h"
#include "tag_files/files.h"
#include "tag_files/tag_files.h"
#include "cache/cache_files.h"
#include "scenario/scenario_definitions.h"
#include "effects/particle_system_definitions.h"
#include "game/game.h"
#include "cache_file_formats.h"
#include "cache_subengine.h"
#include "custom_edition_cache.h"
#include "custom_edition_maps.h"
#include "map_loading.h"
#include "custom_edition_errors.h"
#include "modern_shadows.h"
#include "tag_schema.h"
#include "map_share.h"
#include "opensauce_cache.h"
#include "../src/steam_workshop.h"

#include <stdlib.h>
#include <string.h>
#include <xtl.h>

extern unsigned long halo_custom_edition_tag_cache_capacity(void);
extern void platform_translate_data_path(const char *xbox_path, char *host_path, unsigned long host_path_size);
extern int platform_enum_host_files(const char *host_dir,
	void (*callback)(const char *name, void *context), void *context);

/* ---------- constants */

#define MAP_FILE_EXTENSION ".map"
#define YELO_FILE_EXTENSION ".yelo"
/* as the cache file loader's own map paths */
#define MAP_PATH_SIZE 256
/* where a cache header keeps the file's length (cache_files.c) */
#define CACHE_FILE_HEADER_FILE_LENGTH_OFFSET 0x08

/* (the validator has room for the tag cache's tags) */
typedef char verify_custom_edition_tag_cache_bytes[
	CUSTOM_EDITION_TAG_CACHE_BYTES <= TAG_VALIDATE_MAXIMUM_TAG_CACHE_SIZE ? 1 : -1];

/* the combined offset space: the map (CUSTOM_EDITION_CACHE_FILE_MAXIMUM_BYTES
at most), the Ogg Vorbis sounds decoded at load (custom_edition_sounds.c)
after the largest map it takes, then resource map extent tokens */
#define COMBINED_DECODED_OFFSET 0x40000000UL
#define COMBINED_TOKEN_BASE 0x50000000UL
#define COMBINED_OFFSET_LIMIT 0x80000000UL

/* The renderer write-protects the memory it has made textures of and learns
of changes to it from the faults writes take (port/linux/src/memory_watch.c);
the kernel fails a read into such memory instead of faulting. Reads for the
game therefore land here first and are copied, as the platform's own file
layer does (port/linux/src/xbox_files.c, read_at). */
#define READ_STAGING_BYTES 0x10000

/* ---------- structures */

struct custom_edition_file
{
	FILE *stream;
	struct cache_file_source source;
};

struct custom_edition_virtual_extent
{
	uint64_t file_offset;
	uint32_t size;
	uint8_t resource_type;
};

struct custom_edition_jet
{
	struct custom_edition_jet *next;
	struct particle_system_physics_constant constants[NUMBER_OF_JET_TYPE_DEFINITION_PHYSICS_CONSTANTS];
};

struct custom_edition_cache_globals
{
	struct custom_edition_jet *jets;
	boolean tags_loaded;
	/* the loaded map's file (custom_edition_cache_loaded_path), while it
	is open */
	char map_path[MAP_PATH_SIZE];
	char last_load_error[256];
	/* the Halo PC behaviours the loaded map relies on (enum
	custom_edition_behaviour, flags) */
	uint32_t behaviours;
	/* the tag cache and the bytes of it the loaded tags use */
	uint8_t *tag_cache;
	uint32_t loaded_bytes;
	/* the tag cache the map's structure BSPs load to the top of, and the
	length of its cache data */
	uint32_t tag_cache_bytes;
	uint32_t file_length;
	struct custom_edition_file map;
	struct custom_edition_file resource_files[NUMBER_OF_RESOURCE_MAP_TYPES];
	struct resource_map resource_map_storage[NUMBER_OF_RESOURCE_MAP_TYPES];
	struct resource_map *resource_maps[NUMBER_OF_RESOURCE_MAP_TYPES];
	struct custom_edition_virtual_extent *extents;
	uint32_t extent_count;
	uint32_t extent_capacity;
	uint32_t extent_virtual_next;
	byte read_staging[READ_STAGING_BYTES];
};

/* ---------- globals */

static struct custom_edition_cache_globals custom_edition_cache_globals;

/* ---------- private code */

/* (port_config.c & xbox_files.c) */
int config_boolean(char const *name);
int platform_stream_seek64(FILE *stream, unsigned long long offset, int whence);
int platform_stream_size64(FILE *stream, unsigned long long *out_size);

/* why Custom Edition maps cannot run at all, when a cache's own checks
found nothing wrong: no tag cache to load them into */
static char const *custom_edition_unavailable_reason(
	void)
{
#ifdef HALO_64BIT
	return "Custom Edition maps are not supported on the 64-bit builds yet";
#else
	return config_boolean("game.custom_edition") ?
		"the Custom Edition tag cache could not be reserved at startup (the log's first lines say why)" :
		"Custom Edition maps are turned off (game.custom_edition)";
#endif
}

static int custom_edition_stream_read64(
	FILE *stream,
	uint64_t offset,
	uint32_t size,
	void *buffer)
{
	if (!stream || !buffer)
		return 0;
	if (size == 0)
		return 1;
	if (!platform_stream_seek64(stream, (unsigned long long)offset, SEEK_SET))
		return 0;
	return fread(buffer, 1, size, stream) == size;
}

static int custom_edition_file_read(
	void *context,
	uint64_t offset,
	uint32_t size,
	void *buffer)
{
	return custom_edition_stream_read64((FILE *)context, offset, size, buffer);
}

/* Only the initial checksum reads run on the thread drawing the screen.
The file's usual reader is also used by asynchronous resource requests. */
static int custom_edition_loading_read(
	void *context,
	uint64_t offset,
	uint32_t size,
	void *buffer)
{
	map_loading_pulse();
	return custom_edition_file_read(context, offset, size, buffer);
}

static boolean custom_edition_file_from_stream(
	struct custom_edition_file *file,
	FILE *stream)
{
	uint64_t size = 0;

	memset(file, 0, sizeof(*file));
	file->stream = stream;
	if (!file->stream)
	{
		return FALSE;
	}
	{
		unsigned long long end_pos = 0;
		if (!platform_stream_size64(file->stream, &end_pos))
		{
			fclose(file->stream);
			file->stream = NULL;
			return FALSE;
		}
		size = (uint64_t)end_pos;
	}
	file->source.context = file->stream;
	file->source.read = custom_edition_file_read;
	file->source.size = size;

	return TRUE;
}

static boolean custom_edition_file_open(
	struct custom_edition_file *file,
	char const *path)
{
	return custom_edition_file_from_stream(file, fopen(path, "rb"));
}

static void custom_edition_file_close(
	struct custom_edition_file *file)
{
	if (file->stream)
	{
		fclose(file->stream);
		file->stream = NULL;
	}

	return;
}

static boolean file_path_exists(
	char const *path)
{
	struct file_reference reference;

	return file_exists(file_reference_create_from_path(&reference, path, FALSE));
}

/* whether a Halo Custom Edition install was configured or found, the
platform's h:\ (port/linux/src/xbox_files.c) */
boolean custom_edition_install_present(
	void)
{
	extern char const *platform_custom_edition_root(void);

	return platform_custom_edition_root()[0] != 0;
}

/* the maps folders looked in, in order: custom_maps, yelo_maps, SPV3, then a Halo CE install's */
static char const *maps_folder(
	short index)
{
	switch (index)
	{
	case 0: return CUSTOM_EDITION_MAP_DIRECTORY;
	case 1: return YELO_MAP_DIRECTORY;
	case 2: return SPV3_MAP_DIRECTORY;
	case 3: return CUSTOM_EDITION_INSTALL_MAP_DIRECTORY;
	default: return CUSTOM_EDITION_MAP_DIRECTORY;
	}
}
#define NUMBER_OF_MAPS_FOLDERS 4

static struct
{
	char const *prefix;
	char const *directory;
} const custom_edition_folder_prefixes[] =
{
	{ CUSTOM_EDITION_LEVEL_NAME_PREFIX, CUSTOM_EDITION_MAP_DIRECTORY },
	{ YELO_LEVEL_NAME_PREFIX, YELO_MAP_DIRECTORY },
	{ SPV3_LEVEL_NAME_PREFIX, SPV3_MAP_DIRECTORY },
};

static char const *custom_edition_level_split(
	char const *level_name,
	char const **out_bare_name)
{
	size_t i;

	if (!level_name)
	{
		if (out_bare_name) *out_bare_name = "";
		return NULL;
	}
	for (i = 0; i < sizeof(custom_edition_folder_prefixes) / sizeof(custom_edition_folder_prefixes[0]); i++)
	{
		char const *prefix = custom_edition_folder_prefixes[i].prefix;
		size_t plen = strlen(prefix);
		if (strlen(level_name) >= plen &&
			_strnicmp(level_name, prefix, plen - 1) == 0 &&
			(level_name[plen - 1] == '\\' || level_name[plen - 1] == '/'))
		{
			if (out_bare_name)
				*out_bare_name = level_name + plen;
			return custom_edition_folder_prefixes[i].directory;
		}
	}
	if (out_bare_name)
		*out_bare_name = tag_name_strip_path(level_name);
	return NULL;
}

/* whether <folder><name><extension> (exact extension only), made in path, exists */
static boolean maps_folder_has_exact(
	char const *folder,
	char const *name,
	char const *extension,
	char *path)
{
	/* (the install's only when there is one: an Xbox drive of the save
	folder is made when first looked in, port/linux/src/xbox_files.c) */
	if (strlen(folder) + strlen(name) + strlen(extension) >= MAP_PATH_SIZE ||
		(!strcmp(folder, CUSTOM_EDITION_INSTALL_MAP_DIRECTORY) && !custom_edition_install_present()))
	{
		return FALSE;
	}
	sprintf(path, "%s%s%s", folder, name, extension);

	return file_path_exists(path);
}

/* whether <folder><name><extension> (or .yelo for maps), made in path, exists */
static boolean maps_folder_has(
	char const *folder,
	char const *name,
	char const *extension,
	char *path)
{
	boolean prefer_yelo = !strcmp(extension, MAP_FILE_EXTENSION) &&
		(!strcmp(folder, YELO_MAP_DIRECTORY) || !strcmp(folder, SPV3_MAP_DIRECTORY));

	if (prefer_yelo)
	{
		if (maps_folder_has_exact(folder, name, YELO_FILE_EXTENSION, path))
			return TRUE;
		return maps_folder_has_exact(folder, name, extension, path);
	}
	if (maps_folder_has_exact(folder, name, extension, path))
		return TRUE;
	if (!strcmp(extension, MAP_FILE_EXTENSION))
		return maps_folder_has_exact(folder, name, YELO_FILE_EXTENSION, path);
	return FALSE;
}

static struct custom_edition_folders map_folders;
static boolean map_folders_read;

const struct custom_edition_folders *custom_edition_map_folders(void)
{
	extern void platform_translate_path(const char *path, char *host_path, unsigned long size);

	if (!map_folders_read)
	{
		char root[1024];

		platform_translate_path(CUSTOM_EDITION_MAP_DIRECTORY, root, sizeof(root));
		custom_edition_folders_read(&map_folders, root);
		map_folders_read = TRUE;
	}
	return &map_folders;
}

static boolean map_version_matches(char const *path, unsigned long version)
{
	unsigned long found;

	return !version || (map_share_map_version(path, &found) && found == version);
}

/* Folder names come only from the local listing. A host names a level and
a version, so a client can keep its copy in a different folder. */
static boolean map_in_subfolder(char const *name, unsigned long version, char *path)
{
	const struct custom_edition_folders *folders = custom_edition_map_folders();
	int index = custom_edition_folder_find(folders, name);

	for (; index >= 0 && index < folders->count; index++)
	{
		const struct custom_edition_folder_map *map = &folders->maps[index];

		if (csstrcasecmp(map->name, name))
			break;
		sprintf(path, "%s%s\\%s.map", CUSTOM_EDITION_MAP_DIRECTORY, map->folder, map->name);
		if (file_path_exists(path) && map_version_matches(path, version))
			return TRUE;
	}
	return FALSE;
}

static boolean map_by_name(char const *name, unsigned long version, char *path)
{
	return (maps_folder_has(maps_folder(0), name, MAP_FILE_EXTENSION, path) && map_version_matches(path, version)) ||
		map_in_subfolder(name, version, path) ||
		(maps_folder_has(maps_folder(1), name, MAP_FILE_EXTENSION, path) && map_version_matches(path, version));
}

/* A download beside another version keeps its hash suffix. Without a
version, accept only an unambiguous name. With one, check the file itself
(the digits are only a hint, and 00000000 also denotes version 1). */
static boolean hashed_map_matches(char const *file, char const *name, unsigned long version)
{
	size_t length = strlen(name);
	char digits[MAP_SHARE_NAME_DIGITS + 1];

	if (!map_share_name_hashed(file) || (size_t)map_share_name_base_length(file) != length ||
		_strnicmp(file, name, length))
		return FALSE;
	if (version <= 1)
		return TRUE;
	sprintf(digits, "%08lx", version);
	return !strcmp(file + length + 1, digits);
}

static boolean map_by_hash(char const *name, unsigned long version, char *path)
{
	const struct custom_edition_folders *folders = custom_edition_map_folders();
	char pattern[MAP_PATH_SIZE];
	WIN32_FIND_DATAA data;
	HANDLE find;
	int index, count = 0;

	if (map_share_name_hashed(name) ||
		strlen(CUSTOM_EDITION_MAP_DIRECTORY) + strlen(name) + 1 + MAP_SHARE_NAME_DIGITS + 4 >= MAP_PATH_SIZE)
		return FALSE;
	sprintf(pattern, "%s%s_*%s", CUSTOM_EDITION_MAP_DIRECTORY, name, MAP_FILE_EXTENSION);
	find = FindFirstFileA(pattern, &data);
	if (find != INVALID_HANDLE_VALUE)
	{
		do
		{
			char file[sizeof(data.cFileName) + 1];
			size_t length;

			memcpy(file, data.cFileName, sizeof(data.cFileName));
			file[sizeof(data.cFileName)] = 0;
			length = strlen(file);
			if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || length <= 4)
				continue;
			file[length - 4] = 0;
			if (!hashed_map_matches(file, name, version))
				continue;
			sprintf(path, "%s%s.map", CUSTOM_EDITION_MAP_DIRECTORY, file);
			if (map_version_matches(path, version))
				count++;
		} while (count < (version ? 1 : 2) && FindNextFileA(find, &data));
		CloseHandle(find);
	}
	for (index = 0; index < folders->count && count < (version ? 1 : 2); index++)
	{
		const struct custom_edition_folder_map *map = &folders->maps[index];
		char candidate[MAP_PATH_SIZE];

		if (!hashed_map_matches(map->name, name, version))
			continue;
		sprintf(candidate, "%s%s\\%s.map", CUSTOM_EDITION_MAP_DIRECTORY, map->folder, map->name);
		if (file_path_exists(candidate) && map_version_matches(candidate, version))
		{
			strcpy(path, candidate);
			count++;
		}
	}
	return count == 1;
}

/* the file the map `map_name` names (a level name or a file name),
whatever version a network game is on (custom_edition_map_file_named) */
static boolean custom_edition_map_named(
	char const *map_name,
	char *path)
{
	char const *name = NULL;
	char const *preferred_dir = custom_edition_level_split(map_name, &name);
	short folder;

	if (preferred_dir)
	{
		if (maps_folder_has(preferred_dir, name, MAP_FILE_EXTENSION, path))
			return TRUE;
		if (!_stricmp(preferred_dir, CUSTOM_EDITION_MAP_DIRECTORY) &&
			(map_in_subfolder(name, 0, path) ||
			 maps_folder_has(CUSTOM_EDITION_INSTALL_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path)))
			return TRUE;
		if (!_stricmp(preferred_dir, YELO_MAP_DIRECTORY))
		{
			char const *leaf = tag_name_strip_path(name);
			if (leaf != name && maps_folder_has(YELO_MAP_DIRECTORY, leaf, MAP_FILE_EXTENSION, path))
				return TRUE;
		}
	}
	else
	{
		for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
		{
			char const *dir = maps_folder(folder);
			if (!_stricmp(dir, SPV3_MAP_DIRECTORY))
				continue;
			if (maps_folder_has(dir, name, MAP_FILE_EXTENSION, path))
				return TRUE;
			if (folder == 0 && map_in_subfolder(name, 0, path))
				return TRUE;
		}
	}
	if (!preferred_dir || !_stricmp(preferred_dir, CUSTOM_EDITION_MAP_DIRECTORY))
	{
		if (map_by_hash(name, 0, path))
			return TRUE;
		/* (a level name of a build of before, the map named for its hash: the
		map given its name back, if the hash is still its) */
		if (map_share_name_hashed(name) && strlen(name) < MAP_PATH_SIZE)
		{
			char base[MAP_PATH_SIZE];
			char digits[MAP_SHARE_NAME_DIGITS + 1];
			byte hash[MAP_SHARE_HASH_BYTES];
			short length = map_share_name_base_length(name);

			memcpy(base, name, (size_t)length);
			base[length] = 0;
			if ((maps_folder_has(maps_folder(0), base, MAP_FILE_EXTENSION, path) || map_in_subfolder(base, 0, path)) &&
				map_share_map_hash(path, hash))
			{
				map_share_hash_digits(hash, digits);
				if (!strcmp(name + length + 1, digits))
					return TRUE;
			}
		}
	}
	return FALSE;
}

/* the file of a network game's map of its version, as last looked for: the
game asks for the map's file many times a frame, so it is looked for again
a second later, or once the maps have changed (custom_edition_map_paths_forget) */
static struct
{
	char name[MAP_PATH_SIZE];
	unsigned long version;
	boolean found;
	char path[MAP_PATH_SIZE];
	unsigned long looked_at;
} custom_edition_version_lookup;

void custom_edition_map_paths_forget(
	void)
{
	custom_edition_version_lookup.looked_at = 0;
	custom_edition_folders_free(&map_folders);
	map_folders_read = FALSE;
}

/* the file that holds the map `map_name` names (a level name or a file
name): in a network game on that map, the file of its version, and none
if this machine has none (a download's, or another version's, is not
loaded in its place); else custom_edition_map_named's */
static boolean custom_edition_map_path(
	char const *map_name,
	char *path)
{
	unsigned long version;

	if (map_share_game_map_version(map_name, &version) && version)
	{
		unsigned long now = GetTickCount() | 1;

		if (custom_edition_version_lookup.looked_at && now - custom_edition_version_lookup.looked_at < 1000 &&
			custom_edition_version_lookup.version == version && !csstrcasecmp(custom_edition_version_lookup.name, map_name))
		{
			if (custom_edition_version_lookup.found)
				strcpy(path, custom_edition_version_lookup.path);
			return custom_edition_version_lookup.found;
		}
		if (strlen(map_name) >= MAP_PATH_SIZE)
			return FALSE;
		custom_edition_version_lookup.found = custom_edition_map_find_version(map_name, version, path);
		strcpy(custom_edition_version_lookup.name, map_name);
		strcpy(custom_edition_version_lookup.path, custom_edition_version_lookup.found ? path : "");
		custom_edition_version_lookup.version = version;
		custom_edition_version_lookup.looked_at = now;
		return custom_edition_version_lookup.found;
	}

	return custom_edition_map_named(map_name, path);
}

static boolean custom_edition_parent_dir(
	char const *file_path,
	char *out_dir)
{
	char const *b;
	char const *f;
	char const *sep;
	size_t len;

	if (!file_path || !file_path[0])
		return FALSE;
	b = strrchr(file_path, '\\');
	f = strrchr(file_path, '/');
	sep = b && f ? (b > f ? b : f) : (b ? b : f);
	if (!sep)
		return FALSE;
	len = (size_t)(sep - file_path) + 1;
	if (len >= MAP_PATH_SIZE)
		return FALSE;
	memcpy(out_dir, file_path, len);
	out_dir[len] = 0;
	return TRUE;
}

static boolean map_path_is_spv3_dir(
	char const *map_path)
{
	return map_path != NULL &&
		_strnicmp(map_path, SPV3_MAP_DIRECTORY, strlen(SPV3_MAP_DIRECTORY)) == 0;
}

static boolean custom_edition_resource_map_path_for_map_mod(
	char const *map_path,
	char const *mod_name,
	enum resource_map_type type,
	char *path)
{
	char const *name = resource_map_type_describe(type);
	char map_dir[MAP_PATH_SIZE];
	char prefixed[128];

	if (mod_name && mod_name[0])
	{
		snprintf(prefixed, sizeof(prefixed), "%s_%s", mod_name, name);
		if (custom_edition_parent_dir(map_path, map_dir) &&
			maps_folder_has_exact(map_dir, prefixed, MAP_FILE_EXTENSION, path))
			return TRUE;
		if (map_path && _strnicmp(map_path, YELO_MAP_DIRECTORY, strlen(YELO_MAP_DIRECTORY)) == 0 &&
			maps_folder_has_exact(YELO_MAP_DIRECTORY, prefixed, MAP_FILE_EXTENSION, path))
			return TRUE;
	}
	if (custom_edition_parent_dir(map_path, map_dir) &&
		maps_folder_has_exact(map_dir, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (map_path && _strnicmp(map_path, YELO_MAP_DIRECTORY, strlen(YELO_MAP_DIRECTORY)) == 0 &&
		maps_folder_has_exact(YELO_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (maps_folder_has_exact(CUSTOM_EDITION_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (maps_folder_has_exact(CUSTOM_EDITION_INSTALL_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (map_path_is_spv3_dir(map_path) &&
		maps_folder_has_exact(SPV3_MAP_DIRECTORY, name, MAP_FILE_EXTENSION, path))
		return TRUE;
	if (!map_path_is_spv3_dir(map_path) && !custom_edition_install_present() &&
		steam_workshop_custom_edition_resource(name, NULL))
	{
		path[0] = 0;
		return TRUE;
	}
	if (custom_edition_parent_dir(map_path, map_dir))
		snprintf(path, MAP_PATH_SIZE, "%s%s%s", map_dir, name, MAP_FILE_EXTENSION);
	else
		snprintf(path, MAP_PATH_SIZE, "%s%s%s", maps_folder(0), name, MAP_FILE_EXTENSION);

	return FALSE;
}

/* A joiner, the loader and map sharing all use the same resource order. */
static boolean custom_edition_resource_map_open_for_map(
	char const *map_path,
	char const *mod_name,
	short type,
	struct custom_edition_file *file,
	char *description)
{
	char const *name = resource_map_type_describe((enum resource_map_type)type);
	FILE *stream = NULL;

	if (!custom_edition_resource_map_path_for_map_mod(map_path, mod_name, (enum resource_map_type)type, description))
	{
		sprintf(description, "%s%s", name, MAP_FILE_EXTENSION);
		return FALSE;
	}
	if (description[0])
		return custom_edition_file_open(file, description);
	sprintf(description, "MCC halo1/maps/custom_edition/%s.map", name);
	if (!steam_workshop_custom_edition_resource(name, &stream))
		return FALSE;
	error(_error_silent, "custom edition: using '%s'", description);
	return custom_edition_file_from_stream(file, stream);
}

static boolean custom_edition_resource_map_open(
	short type,
	struct custom_edition_file *file,
	char *description)
{
	char const *name = resource_map_type_describe((enum resource_map_type)type);
	FILE *stream = NULL;

	if (!custom_edition_resource_map_file_path(type, description))
	{
		sprintf(description, "%s%s", name, MAP_FILE_EXTENSION);
		return FALSE;
	}
	if (description[0])
		return custom_edition_file_open(file, description);
	sprintf(description, "MCC halo1/maps/custom_edition/%s.map", name);
	if (!steam_workshop_custom_edition_resource(name, &stream))
		return FALSE;
	error(_error_silent, "custom edition: using '%s'", description);
	return custom_edition_file_from_stream(file, stream);
}

/* the locale resource map custom_edition_locale_open opened */
static struct
{
	boolean open;
	struct custom_edition_file file;
	struct resource_map map;
} custom_edition_locale;

/* a unicode string list tag: its strings' block (count, address and
definition), each element a tag_data of the string's UTF-16 characters
(size, then the address 12 bytes in) */
#define STRING_LIST_HEADER_BYTES 12
#define STRING_LIST_ELEMENT_BYTES 20
#define STRING_LIST_ELEMENT_ADDRESS_OFFSET 12
#define STRING_LIST_MAXIMUM_COUNT 32767

boolean custom_edition_locale_open(
	void)
{
	char path[MAP_PATH_SIZE];

	custom_edition_locale_close();
	if (!custom_edition_resource_map_open(_resource_map_locale, &custom_edition_locale.file, path))
	{
		return FALSE;
	}
	if (resource_map_open(&custom_edition_locale.file.source, _resource_map_locale, &custom_edition_locale.map) !=
		_cache_file_status_ok)
	{
		error(_error_silent, "custom edition: '%s' is not a locale resource map", path);
		custom_edition_file_close(&custom_edition_locale.file);
		return FALSE;
	}
	custom_edition_locale.open = TRUE;

	return TRUE;
}

void custom_edition_locale_close(
	void)
{
	if (custom_edition_locale.open)
	{
		resource_map_close(&custom_edition_locale.map);
		custom_edition_file_close(&custom_edition_locale.file);
		custom_edition_locale.open = FALSE;
	}

	return;
}

struct custom_edition_string_list *custom_edition_locale_strings(
	char const *name)
{
	struct resource_map const *map = &custom_edition_locale.map;
	struct resource_map_item const *item = NULL;
	struct custom_edition_string_list *list = NULL;
	byte *tag;
	int32_t count, index;
	uint32_t address, text_bytes = 0;
	unsigned short *characters;

	for (index = 0; custom_edition_locale.open && index < map->item_count && !item; index++)
	{
		if (!csstrcasecmp(map->items[index].name, name))
		{
			item = &map->items[index];
		}
	}
	if (!item || item->size < STRING_LIST_HEADER_BYTES || !(tag = malloc(item->size)))
	{
		return NULL;
	}
	if (!custom_edition_locale.file.source.read(custom_edition_locale.file.source.context, item->data_offset, item->size, tag))
	{
		goto done;
	}
	/* (the tag's addresses count from its start; every string lies within
	it, so together they are no longer than it) */
	memcpy(&count, tag, sizeof(count));
	memcpy(&address, tag + sizeof(count), sizeof(address));
	if (count <= 0 || count > STRING_LIST_MAXIMUM_COUNT || address > item->size ||
		(uint32_t)count > (item->size - address) / STRING_LIST_ELEMENT_BYTES)
	{
		goto done;
	}
	for (index = 0; index < count; index++)
	{
		byte const *element = tag + address + (uint32_t)index * STRING_LIST_ELEMENT_BYTES;
		int32_t size;
		uint32_t data;

		memcpy(&size, element, sizeof(size));
		memcpy(&data, element + STRING_LIST_ELEMENT_ADDRESS_OFFSET, sizeof(data));
		if (size < 0 || (size & 1) || data > item->size || (uint32_t)size > item->size - data ||
			(uint32_t)size > item->size - text_bytes)
		{
			goto done;
		}
		text_bytes += (uint32_t)size;
	}
	/* one block: the list, its strings' addresses and lengths, then their
	characters, each terminated */
	list = malloc(sizeof(*list) + (size_t)count * (sizeof(*list->strings) + sizeof(*list->lengths)) +
		(size_t)text_bytes + (size_t)count * sizeof(unsigned short));
	if (!list)
	{
		goto done;
	}
	list->count = count;
	list->strings = (unsigned short const **)(list + 1);
	list->lengths = (long *)(list->strings + count);
	characters = (unsigned short *)(list->lengths + count);
	for (index = 0; index < count; index++)
	{
		byte const *element = tag + address + (uint32_t)index * STRING_LIST_ELEMENT_BYTES;
		int32_t size;
		uint32_t data;
		long length;

		memcpy(&size, element, sizeof(size));
		memcpy(&data, element + STRING_LIST_ELEMENT_ADDRESS_OFFSET, sizeof(data));
		memcpy(characters, tag + data, (size_t)size);
		length = size / 2;
		if (!length || characters[length - 1])
		{
			characters[length++] = 0;
		}
		list->strings[index] = characters;
		list->lengths[index] = length;
		characters += length;
	}

done:
	free(tag);

	return list;
}

static void custom_edition_cache_files_close(
	void)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	short type;

	for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
	{
		if (globals->resource_maps[type])
		{
			resource_map_close(globals->resource_maps[type]);
			globals->resource_maps[type] = NULL;
		}
		custom_edition_file_close(&globals->resource_files[type]);
	}
	custom_edition_file_close(&globals->map);
	if (globals->extents)
		free(globals->extents);
	globals->extents = NULL;
	globals->extent_count = 0;
	globals->extent_capacity = 0;
	globals->extent_virtual_next = COMBINED_TOKEN_BASE;
	globals->map_path[0] = 0;

	return;
}

/* Converts the loaded map's models for this build from its model data,
which is read for the purpose and let go. */
static boolean custom_edition_cache_models_convert(
	uint8_t *tag_cache,
	struct custom_edition_load_report const *report)
{
	struct custom_edition_file const *map = &custom_edition_cache_globals.map;
	byte *model_data = malloc(report->model_data_bytes + 1);
	boolean success = FALSE;

	if (!model_data)
	{
		custom_edition_cache_error(_cache_file_status_out_of_memory, _resource_map_none);
		error(_error_silent, "custom edition: out of memory for 0x%lX bytes of model data", (unsigned long)report->model_data_bytes);
	}
	else if (!map->source.read(map->source.context, report->model_data_offset, report->model_data_bytes, model_data))
	{
		custom_edition_cache_error(_cache_file_status_read_failed, _resource_map_none);
		error(_error_silent, "custom edition: cannot read the model data");
	}
	else
	{
		success = custom_edition_models_convert(
			tag_cache,
			report->tag_data_bytes + report->resource_tag_bytes,
			report,
			model_data);
	}
	/* (the game's free, debug_free, does not take NULL) */
	if (model_data)
		free(model_data);

	return success;
}

/* the Halo PC behaviours this build follows (cache_file_formats.c and
hud_draw.c) */
#define FOLLOWED_BEHAVIOURS ( \
	1U << _custom_edition_behaviour_gearbox_multitexture_blend_modes | \
	1U << _custom_edition_behaviour_invert_detail_after_reflection | \
	1U << _custom_edition_behaviour_hud_number_scale | \
	1U << _custom_edition_behaviour_disable_bitmap_hud_scale_flags | \
	1U << _custom_edition_behaviour_block_multitexture_overlays)

/* logs each Halo PC behaviour the map relies on, and whether this build
follows it */
static void custom_edition_behaviours_log(
	uint32_t behaviours)
{
	short behaviour;

	for (behaviour = 0; behaviour < NUMBER_OF_CUSTOM_EDITION_BEHAVIOURS; behaviour++)
	{
		if (!((behaviours >> behaviour) & 1))
			continue;
		if (behaviour == _custom_edition_behaviour_gearbox_meters ||
			behaviour == _custom_edition_behaviour_old_widescreen_fix)
		{
			error(_error_silent,
				"custom edition: relies on Halo PC's %s (Chimera's map list), partially supported (HUD tint/warning placement)",
				custom_edition_behaviour_name(behaviour));
			continue;
		}
		error(
			_error_silent,
			(FOLLOWED_BEHAVIOURS >> behaviour) & 1 ?
				"custom edition: relies on Halo PC's %s (Chimera's map list), which this build follows" :
				"custom edition: relies on Halo PC's %s (Chimera's map list), which this build does not do yet",
			custom_edition_behaviour_name(behaviour));
	}

	return;
}

static int custom_edition_extent_allocate(
	void *context,
	enum resource_map_type type,
	int is_fallback,
	uint64_t file_offset,
	uint32_t size,
	uint32_t *out_virtual_offset)
{
	struct custom_edition_cache_globals *globals = (struct custom_edition_cache_globals *)context;
	uint32_t idx;

	(void)is_fallback;
	if (!globals || !out_virtual_offset || type <= _resource_map_none || type >= NUMBER_OF_RESOURCE_MAP_TYPES)
		return 0;
	if (!globals->resource_maps[type] || !globals->resource_files[type].stream ||
		file_offset > globals->resource_files[type].source.size ||
		(uint64_t)size > globals->resource_files[type].source.size - file_offset)
		return 0;
	if (globals->extent_count >= 0x10000000U)
		return 0;

	if (globals->extent_count == globals->extent_capacity)
	{
		uint32_t new_cap = globals->extent_capacity ? globals->extent_capacity * 2U : 2048U;
		struct custom_edition_virtual_extent *grown = (struct custom_edition_virtual_extent *)malloc(
			(size_t)new_cap * sizeof(*grown));
		if (!grown)
			return 0;
		if (globals->extents && globals->extent_count > 0)
			memcpy(grown, globals->extents, (size_t)globals->extent_count * sizeof(*grown));
		if (globals->extents)
			free(globals->extents);
		globals->extents = grown;
		globals->extent_capacity = new_cap;
	}
	idx = globals->extent_count++;
	globals->extents[idx].file_offset = file_offset;
	globals->extents[idx].size = size;
	globals->extents[idx].resource_type = (uint8_t)type;
	*out_virtual_offset = COMBINED_TOKEN_BASE + idx;
	return 1;
}

struct custom_edition_room_context
{
	uint8_t *tag_cache;
	struct custom_edition_load_report *report;
};

static void *custom_edition_tag_validate_room(
	unsigned long size,
	void *context)
{
	struct custom_edition_room_context *ctx = (struct custom_edition_room_context *)context;
	uint32_t used;
	uint32_t aligned;
	uint32_t limit;

	if (!ctx || !ctx->tag_cache || !ctx->report || size == 0)
		return NULL;
	used = ctx->report->tag_data_bytes + ctx->report->resource_tag_bytes;
	aligned = (used + 3U) & ~3U;
	limit = ctx->report->lowest_structure_bsp_address > CUSTOM_EDITION_TAG_CACHE_ADDRESS ?
		(ctx->report->lowest_structure_bsp_address - CUSTOM_EDITION_TAG_CACHE_ADDRESS) :
		ctx->report->tag_cache_bytes;
	if (limit > ctx->report->tag_cache_bytes)
		limit = ctx->report->tag_cache_bytes;
	if (aligned < used || aligned > limit || size > (unsigned long)(limit - aligned))
		return NULL;

	ctx->report->resource_tag_bytes = aligned + (uint32_t)size - ctx->report->tag_data_bytes;
	return ctx->tag_cache + aligned;
}

/* The tags custom_edition_cache_load loaded and custom_edition_cache_convert
converted, checked as an Xbox map's are before the game reads them
(port/linux/game/tag_validate.c): their pixels and samples in the files of
the combined offset space, and the sounds decoded at load. */
static boolean custom_edition_cache_tags_validate(
	uint8_t *tag_cache,
	struct custom_edition_load_report *report)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	struct tag_validate_file_range ranges[MAXIMUM_TAG_VALIDATE_FILE_RANGES];
	struct custom_edition_room_context room_ctx;
	short range_count = 0;
	boolean ok;

	ranges[range_count].offset = 0;
	ranges[range_count++].size = report->identity.file_length;
	ranges[range_count].offset = COMBINED_DECODED_OFFSET;
	ranges[range_count++].size = custom_edition_sounds_decoded_bytes();
	if (globals->extent_count > 0)
	{
		ranges[range_count].offset = COMBINED_TOKEN_BASE;
		ranges[range_count++].size = COMBINED_OFFSET_LIMIT - COMBINED_TOKEN_BASE;
	}
	room_ctx.tag_cache = tag_cache;
	room_ctx.report = report;
	tag_validate_set_room_proc(custom_edition_tag_validate_room, &room_ctx);
	ok = tag_validate_custom_edition_tags(
		tag_cache,
		(long)(report->tag_data_bytes + report->resource_tag_bytes),
		report->tag_cache_bytes,
		ranges,
		range_count,
		game_connection() == _game_connection_local,
		report->identity.name);
	tag_validate_set_room_proc(NULL, NULL);
	if (!ok)
	{
		return FALSE;
	}
	if (tag_validate_corrections())
	{
		error(_error_silent, "custom edition: the map's tags needed %ld corrections (above)",
			tag_validate_corrections());
	}

	return TRUE;
}

static void custom_edition_sound_progress(long done, long total)
{
	map_loading_conversion(.15f + .4f * ((float)done / total));
}

static void custom_edition_tag_progress(int32_t done, int32_t total)
{
	map_loading_conversion(.55f + .2f * ((float)done / total));
}

/* Both creation functions read the type's constants, even when a state
selects the function. The jet's third constant is an optional switch.
After validation, keep the extended block with the loaded map. */
static boolean custom_edition_particle_constants(
	struct particle_system_type *type)
{
	struct particle_system_type_state *states = type->type_states.address;
	struct tag_block *constants = &type->physics_constants;
	boolean jet = type->initial_particle_creation_physics == _particle_system_type_create_jet;
	boolean explosion = type->initial_particle_creation_physics == _particle_system_type_create_explosion;
	long i;

	/* (the particle update skips types disabled by the author or the sprite check) */
	if (TEST_FLAG(type->flags, _particle_system_type_disabled_bit))
		return TRUE;
	for (i = 0; i < type->type_states.count; i++)
	{
		if (states[i].particle_creation_physics == _particle_system_type_create_jet)
			jet = TRUE;
		if (states[i].particle_creation_physics == _particle_system_type_create_explosion)
			explosion = TRUE;
	}
	if (explosion && constants->count < NUMBER_OF_EXPLOSION_TYPE_DEFINITION_PHYSICS_CONSTANTS)
		return FALSE;
	if (jet && constants->count < NUMBER_OF_JET_TYPE_DEFINITION_PHYSICS_CONSTANTS)
	{
		struct custom_edition_jet *copy;

		if (constants->count != _jet_type_definition_physics_constant_rotates_up)
			return FALSE;
		copy = malloc(sizeof(*copy));
		if (!copy)
			return custom_edition_cache_error(_cache_file_status_out_of_memory, _resource_map_none);
		memcpy(copy->constants, constants->address, constants->count * sizeof(*copy->constants));
		copy->constants[_jet_type_definition_physics_constant_rotates_up].k = 0.0f;
		copy->next = custom_edition_cache_globals.jets;
		custom_edition_cache_globals.jets = copy;
		constants->address = copy->constants;
		constants->count = NUMBER_OF_JET_TYPE_DEFINITION_PHYSICS_CONSTANTS;
	}
	return TRUE;
}

static boolean custom_edition_particles_convert(
	byte *tag_cache,
	unsigned long loaded_bytes)
{
	struct particle_system_definition *system;
	int32_t tag_index = NONE;

	while ((system = custom_edition_cache_tag_next(tag_cache, loaded_bytes, PARTICLE_SYSTEM_DEFINITION_TAG,
		sizeof(*system), &tag_index)) != NULL)
	{
		struct particle_system_type *types = system->types.address;
		long i;

		for (i = 0; i < system->types.count; i++)
		{
			long count = types[i].physics_constants.count;

			if (!custom_edition_particle_constants(&types[i]))
			{
				error(_error_silent, "custom edition: particle system tag %ld type %ld cannot use %ld constants",
					(long)tag_index, i, count);
				return custom_edition_load_refuse("Its particle effects are incomplete. Check for an updated map.");
			}
			if (types[i].physics_constants.count != count)
				error(_error_silent, "custom edition: particle system tag %ld type %ld jet defaults rotates-up to false",
					(long)tag_index, i);
		}
	}
	return TRUE;
}

/* Makes the tags custom_edition_cache_load loaded into `tag_cache` this
build's: their resource offsets mapped, their bytes converted, then
checked as an Xbox map's tags are; then their bitmaps checked, their
scripts given this build's functions and their models converted, all from
tags the checks passed. */
static boolean custom_edition_cache_tags_convert(
	uint8_t *tag_cache,
	struct custom_edition_load_report *report,
	struct cache_file_identity const *identity,
	char const *map_path)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	uint32_t loaded_bytes = report->tag_data_bytes + report->resource_tag_bytes;
	struct custom_edition_conversion_report conversion;
	enum cache_file_status status;
	long regrouped;

	/* (first: what follows selects tags by group, and a protected map's tag
	table has them scrambled; the references to them keep the real ones) */
	regrouped = tag_validate_custom_edition_infer_groups(
		tag_cache,
		(long)loaded_bytes,
		report->tag_cache_bytes,
		report->identity.name);
	if (regrouped)
	{
		error(
			_error_silent,
			"custom edition: %ld tags had their group (scrambled by map protection) taken from the references to them",
			regrouped);
	}

	globals->extent_count = 0;
	globals->extent_virtual_next = COMBINED_TOKEN_BASE;
	if (!custom_edition_cache_remap_resource_offsets_ex(
		tag_cache,
		loaded_bytes,
		custom_edition_extent_allocate,
		globals))
	{
		error(_error_silent, "custom edition: resource token table exhausted");
		return FALSE;
	}
	/* (before the conversion, which silences sounds this build cannot play) */
	if (!custom_edition_sounds_decode(tag_cache, loaded_bytes, report->tag_count, (long)COMBINED_DECODED_OFFSET,
		COMBINED_TOKEN_BASE - COMBINED_DECODED_OFFSET, custom_edition_sound_progress))
		return custom_edition_load_refuse("Its sounds could not be read. Check for an updated map.");
	map_loading_conversion(.55f);
	/* A node's parent affects poses. Keep the same tree as older peers
	   in network games and their recordings. */
	status = custom_edition_cache_convert(tag_cache, loaded_bytes, report->identity.name,
		game_connection() == _game_connection_local, &conversion, custom_edition_tag_progress);
	if (status != _cache_file_status_ok)
	{
		error(
			_error_silent,
			"custom edition: cannot convert '%s': %s",
			custom_edition_cache_tag_name(tag_cache, loaded_bytes, conversion.problem_tag_index),
			cache_file_status_describe(status));
		return custom_edition_cache_error(status, _resource_map_none);
	}
	if (conversion.animation_graphs_restored)
		error(_error_silent, "custom edition: %ld animation graphs restored from matching models",
			(long)conversion.animation_graphs_restored);
	error(
		_error_silent,
		"custom edition: %ld shaders renumbered, %ld transparent chicago extended shaders made transparent chicago shaders, %ld bitmaps prepared",
		(long)conversion.shaders_retyped,
		(long)conversion.chicago_extended_shaders,
		(long)conversion.bitmaps_prepared);
	custom_edition_cache_globals.behaviours = conversion.behaviours;
	custom_edition_behaviours_log(conversion.behaviours);
	if (conversion.shaders_mistyped)
	{
		error(_error_silent, "custom edition: %ld shaders whose type was not their group's were given their group's",
			(long)conversion.shaders_mistyped);
	}
	if (conversion.bitmaps_made_linear)
	{
		error(_error_silent, "custom edition: %ld bitmaps of sides only Halo PC draws are drawn linear (their first level)",
			(long)conversion.bitmaps_made_linear);
	}
	if (conversion.node_links_cut)
	{
		error(_error_silent, "custom edition: %ld model and animation node links that looped or pointed past the nodes were cut",
			(long)conversion.node_links_cut);
	}
	if (conversion.animation_overlays_disabled)
	{
		error(
			_error_silent,
			"custom edition: %ld animation overlays named animations their graphs do not have and were disabled",
			(long)conversion.animation_overlays_disabled);
	}
	if (conversion.sounds_undecodable)
	{
		error(
			_error_silent,
			"custom edition: %ld sounds use a compression this build cannot decode (Custom Edition's Ogg Vorbis) and will not play",
			(long)conversion.sounds_undecodable);
	}
	if (conversion.hud_placements_rescaled)
	{
		error(
			_error_silent,
			"custom edition: %ld HUD elements drawn from Halo PC's double resolution bitmaps were given half their scale",
			(long)conversion.hud_placements_rescaled);
	}
	if (conversion.effects_made_deterministic)
	{
		error(_error_silent, "custom edition: %ld effects Halo PC marks deterministic were marked so for this build",
			(long)conversion.effects_made_deterministic);
	}
	if (conversion.score_hint_converted)
	{
		error(_error_silent, "custom edition: the multiplayer score hint names the BACK button where Halo PC names a key");
	}

	map_loading_conversion(.75f);
	if (!custom_edition_cache_tags_validate(tag_cache, report))
	{
		switch (tag_validate_refused_group())
		{
		case 'coll': return custom_edition_load_refuse("Its collision data is unsupported. Check for an updated map.");
		case 'antr': return custom_edition_load_refuse("Its animations are unsupported. Check for an updated map.");
		case 'bitm': return custom_edition_load_refuse("Its textures are unsupported. Check for an updated map.");
		case 'snd!': return custom_edition_load_refuse("Its sounds are unsupported. Check for an updated map.");
		case 'mod2': return custom_edition_load_refuse("Its models are unsupported. Check for an updated map.");
		default: return custom_edition_load_refuse("Its map data could not be verified. Check for an updated map.");
		}
	}
	loaded_bytes = report->tag_data_bytes + report->resource_tag_bytes;
	{
		enum cache_subengine_kind kind = opensauce_cache_classify_loaded(
			identity, map_path, tag_cache, loaded_bytes);

		cache_subengine_activate(kind, tag_cache, loaded_bytes, map_path);
	}
	if (!custom_edition_particles_convert(tag_cache, loaded_bytes))
		return FALSE;
	map_loading_conversion(.85f);
	if (!custom_edition_bitmaps_verify(tag_cache, loaded_bytes) ||
		!custom_edition_reordered_bitmaps_find(tag_cache, loaded_bytes, custom_edition_cache_globals.behaviours))
		return custom_edition_load_refuse("Its textures could not be loaded. Check for an updated map.");
	if (!custom_edition_scripts_convert(tag_cache, loaded_bytes))
		return custom_edition_load_refuse("Its scripts are unsupported. Check for an updated map.");
	map_loading_conversion(.92f);
	if (!custom_edition_cache_models_convert(tag_cache, report))
		return custom_edition_cache_error(_cache_file_status_bad_model_part, _resource_map_none);
	return TRUE;
}

/* Whether Custom Edition maps may run (game.custom_edition) and the map
`map_name` names is a Custom Edition cache, whose header is then described
in `identity`. */
static boolean custom_edition_cache_identify(
	char const *map_name,
	struct cache_file_identity *identity)
{
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	boolean identified = FALSE;

	if (!halo_custom_edition_tag_cache() ||
		!custom_edition_map_path(map_name, path) ||
		!custom_edition_file_open(&file, path))
	{
		return FALSE;
	}
	if (cache_file_identify(&file.source, identity) == _cache_file_status_ok &&
		cache_file_format_is_custom_edition_family(identity->format))
	{
		identified = TRUE;
	}
	custom_edition_file_close(&file);

	return identified;
}

/* A new loose or sorted copy could hide another folder's map, the
installed game's copy or a Forge variant with the same level name. */
boolean custom_edition_download_available(
	char const *filename)
{
	char name[64], path[MAP_PATH_SIZE];
	size_t length = strlen(filename);

	if (length < 5 || length >= sizeof(name) || csstrcasecmp(filename + length - 4, ".map"))
		return FALSE;
	strcpy(name, filename);
	name[length - 4] = 0;
	if (!map_share_name_safe(name) || !custom_edition_maps_download_name(name))
		return FALSE;
	custom_edition_map_paths_forget();
	return !custom_edition_map_file_named(name, path) && !maps_folder_has(maps_folder(0), name, ".txt", path);
}

boolean custom_edition_download_valid(
	char const *path,
	unsigned long bytes,
	unsigned long checksum,
	boolean *campaign)
{
	struct custom_edition_file file;
	struct cache_file_identity identity;
	boolean valid;

	if (!halo_custom_edition_tag_cache() || !custom_edition_file_open(&file, path))
		return FALSE;
	valid = cache_file_identify(&file.source, &identity) == _cache_file_status_ok &&
		identity.format == _cache_file_format_custom_edition_cache &&
		(identity.scenario_type == _scenario_type_solo || identity.scenario_type == _scenario_type_multiplayer) &&
		identity.file_size == bytes && bytes <= COMBINED_DECODED_OFFSET && identity.checksum == checksum;
	if (valid)
		*campaign = identity.scenario_type == _scenario_type_solo;
	custom_edition_file_close(&file);
	return valid;
}

static void custom_edition_cache_report_log(
	struct custom_edition_load_report const *report)
{
	error(
		_error_silent,
		"custom edition: %ld tags, 0x%lX bytes of tag data and 0x%lX of tags from resource maps (bitmaps %ld, sounds %ld, loc %ld)",
		(long)report->tag_count,
		(unsigned long)report->tag_data_bytes,
		(unsigned long)report->resource_tag_bytes,
		(long)report->resource_tag_counts[_resource_map_bitmaps],
		(long)report->resource_tag_counts[_resource_map_sounds],
		(long)report->resource_tag_counts[_resource_map_locale]);
	error(
		_error_silent,
		"custom edition: %ld structure BSPs (%ld materials), %ld bitmap and %ld sound ranges checked, %ld pointers relocated, checksum %s",
		(long)report->structure_bsp_count,
		(long)report->structure_bsp_materials_checked,
		(long)report->bitmap_data_ranges_checked,
		(long)report->sound_sample_ranges_checked,
		(long)report->relocated_pointer_count,
		TEST_FLAG(report->warnings, _custom_edition_warning_checksum_mismatch_bit) ? "mismatched" : "matched");
	if (report->scenario_regrouped)
		error(_error_silent, "custom edition: the scenario tag had another group (map protection) and was given the scenario's");

	return;
}

/* ---------- public code */

boolean custom_edition_cache_refuse(
	void const *header,
	char const *build,
	char const *path)
{
	struct custom_edition_file file;
	struct cache_file_identity identity;
	enum cache_file_status status = _cache_file_status_read_failed;
	char map_path[MAP_PATH_SIZE];

	enum cache_file_format header_format = cache_file_header_format(header);

	if (!cache_file_format_is_custom_edition_family(header_format))
	{
		return FALSE;
	}
	/* (why the Custom Edition loader passed it by: what its checks found, or
	why it cannot run any when they found nothing. It reaches the Xbox loader
	from the game's own maps folder, by `path`, a file's or a scenario's) */
	snprintf(map_path, sizeof(map_path), "%s%s%s", cache_files_map_directory(), tag_name_strip_path(path),
		MAP_FILE_EXTENSION);
	if (custom_edition_file_open(&file, path) || custom_edition_file_open(&file, map_path))
	{
		status = cache_file_identify(&file.source, &identity);
		custom_edition_file_close(&file);
	}
	error(
		_error_silent,
		"'%.96s' is a %s (build %.31s) this build cannot run: %s (docs/custom_edition_caches.md)",
		path,
		header_format == _cache_file_format_opensauce_cache ? "OpenSauce cache" : "Halo Custom Edition cache",
		build,
		status != _cache_file_status_ok ? cache_file_status_describe(status) :
		halo_custom_edition_tag_cache() ? "Custom Edition maps are played from the custom_maps folder" :
		custom_edition_unavailable_reason());

	return TRUE;
}

boolean custom_edition_level_name(
	char const *level_name)
{
	return custom_edition_level_split(level_name, NULL) != NULL;
}

boolean custom_edition_map_file_path(
	char const *map_name,
	char *path)
{
	return custom_edition_map_path(map_name, path);
}

boolean custom_edition_map_file_named(
	char const *map_name,
	char *path)
{
	return custom_edition_map_named(map_name, path);
}

boolean custom_edition_map_find_version(
	char const *level_name,
	unsigned long version,
	char *path)
{
	char const *name = NULL;
	char const *preferred_dir = custom_edition_level_split(level_name, &name);
	char pattern[MAP_PATH_SIZE];
	char digits[MAP_SHARE_NAME_DIGITS + 1];
	WIN32_FIND_DATAA data;
	HANDLE find;
	unsigned long found_version;
	boolean found = FALSE;
	short folder;

	if (preferred_dir)
	{
		if (maps_folder_has(preferred_dir, name, MAP_FILE_EXTENSION, path) &&
			map_share_map_version(path, &found_version) && found_version == version)
			return TRUE;
		if (!_stricmp(preferred_dir, CUSTOM_EDITION_MAP_DIRECTORY))
			return map_by_name(name, version, path) || map_by_hash(name, version, path);
		if (!_stricmp(preferred_dir, YELO_MAP_DIRECTORY))
		{
			char const *leaf = tag_name_strip_path(name);
			if (leaf != name && maps_folder_has(YELO_MAP_DIRECTORY, leaf, MAP_FILE_EXTENSION, path) &&
				map_share_map_version(path, &found_version) && found_version == version)
				return TRUE;
		}
	}
	else
	{
		if (map_by_name(name, version, path))
			return TRUE;
		for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
		{
			char const *dir = maps_folder(folder);
			if (!_stricmp(dir, SPV3_MAP_DIRECTORY))
				continue;
			if (maps_folder_has(dir, name, MAP_FILE_EXTENSION, path) &&
				map_share_map_version(path, &found_version) && found_version == version)
			{
				return TRUE;
			}
		}
		if (map_by_hash(name, version, path))
			return TRUE;
	}
	if (preferred_dir && !_stricmp(preferred_dir, YELO_MAP_DIRECTORY))
	{
		char const *hash_dir = YELO_MAP_DIRECTORY;
		char const *hash_ext = YELO_FILE_EXTENSION;
		char const *leaf = tag_name_strip_path(name);
		size_t ext_len = strlen(hash_ext);

		if (strlen(hash_dir) + strlen(leaf) + 1 + MAP_SHARE_NAME_DIGITS + ext_len >= MAP_PATH_SIZE)
			return FALSE;
		sprintf(digits, "%08lx", version);
		sprintf(pattern, "%s%s_*%s", hash_dir, leaf, hash_ext);
		find = FindFirstFileA(pattern, &data);
		if (find == INVALID_HANDLE_VALUE)
			return FALSE;
		do
		{
			char file_name[sizeof(data.cFileName) + 1];
			size_t length;

			memcpy(file_name, data.cFileName, sizeof(data.cFileName));
			file_name[sizeof(data.cFileName)] = 0;
			length = strlen(file_name);
			if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || length <= ext_len)
				continue;
			file_name[length - ext_len] = 0;
			if (!map_share_name_hashed(file_name) || (size_t)map_share_name_base_length(file_name) != strlen(leaf) ||
				_strnicmp(file_name, leaf, strlen(leaf)) || (version != 1 && strcmp(file_name + strlen(leaf) + 1, digits)))
			{
				continue;
			}
			sprintf(path, "%s%s%s", hash_dir, file_name, hash_ext);
			found = map_share_map_version(path, &found_version) && found_version == version;
		} while (!found && FindNextFileA(find, &data));
		CloseHandle(find);
	}

	return found;
}

boolean custom_edition_resource_map_file_path(
	short type,
	char *path)
{
	short folder;

	if (type <= _resource_map_none || type >= NUMBER_OF_RESOURCE_MAP_TYPES)
		return FALSE;
	for (folder = 0; folder < NUMBER_OF_MAPS_FOLDERS; folder++)
	{
		if (!strcmp(maps_folder(folder), SPV3_MAP_DIRECTORY))
			continue;
		if (maps_folder_has_exact(maps_folder(folder), resource_map_type_describe((enum resource_map_type)type),
			MAP_FILE_EXTENSION, path))
		{
			return TRUE;
		}
	}
	/* (there is no Xbox path to an installed MCC resource. Open it by
	type so the installation never becomes a map or download folder) */
	path[0] = 0;
	return !custom_edition_install_present() &&
		steam_workshop_custom_edition_resource(resource_map_type_describe((enum resource_map_type)type), NULL);
}

unsigned long custom_edition_map_resource_maps_needed(
	char const *level_name)
{
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	uint32_t types = 0;

	if (custom_edition_map_path(level_name, path) && custom_edition_file_open(&file, path))
	{
		if (cache_file_resource_maps_needed(&file.source, &types) != _cache_file_status_ok)
			types = 0;
		custom_edition_file_close(&file);
	}
	return types;
}

boolean custom_edition_cache_identify_info(
	char const *level_name,
	struct cache_file_identity *identity,
	unsigned long *out_file_bytes)
{
	char path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	boolean identified = FALSE;

	if (out_file_bytes)
		*out_file_bytes = 0;
	if (!halo_custom_edition_tag_cache() ||
		!custom_edition_map_path(level_name, path) ||
		!custom_edition_file_open(&file, path))
	{
		return FALSE;
	}
	if (out_file_bytes)
		*out_file_bytes = (unsigned long)MIN(file.source.size, 0xFFFFFFFFULL);
	if (cache_file_identify(&file.source, identity) == _cache_file_status_ok &&
		cache_file_format_is_custom_edition_family(identity->format))
	{
		identified = TRUE;
	}
	custom_edition_file_close(&file);
	return identified;
}

boolean custom_edition_folder_has_resource(
	char const *folder,
	short resource_type)
{
	char path[MAP_PATH_SIZE];
	char const *name = resource_map_type_describe((enum resource_map_type)resource_type);

	if (!folder || !folder[0] || !name)
		return FALSE;
	return maps_folder_has(folder, name, MAP_FILE_EXTENSION, path);
}

static void count_folder_maps_cb(const char *name, void *context)
{
	long *count = (long *)context;
	size_t len;

	if (!name || !count)
		return;
	if (!_stricmp(name, "ui.map") || !_stricmp(name, "ui.yelo") ||
		!_stricmp(name, "bitmaps.map") || !_stricmp(name, "sounds.map") || !_stricmp(name, "loc.map"))
	{
		return;
	}
	len = strlen(name);
	if ((len > 4 && !_stricmp(name + len - 4, ".map")) ||
		(len > 5 && !_stricmp(name + len - 5, ".yelo")))
	{
		(*count)++;
	}
}

static long count_folder_maps(char const *xbox_dir)
{
	char host_dir[512];
	long count = 0;

	platform_translate_data_path(xbox_dir, host_dir, sizeof(host_dir));
	if (host_dir[0])
		platform_enum_host_files(host_dir, count_folder_maps_cb, &count);
	return count;
}

boolean custom_edition_spv3_ui_present(
	void)
{
	char path[MAP_PATH_SIZE];

	return maps_folder_has(SPV3_MAP_DIRECTORY, "ui", MAP_FILE_EXTENSION, path);
}

boolean custom_edition_spv3_map_present(
	char const *map_name)
{
	char path[MAP_PATH_SIZE];
	char const *bare;

	if (!map_name || !map_name[0])
		return FALSE;
	bare = tag_name_strip_path(map_name);
	return maps_folder_has(SPV3_MAP_DIRECTORY, bare, MAP_FILE_EXTENSION, path);
}

long custom_edition_spv3_map_count(
	void)
{
	return count_folder_maps("d:\\spv34_maps");
}

char const *custom_edition_cache_loaded_path(
	void)
{
	return custom_edition_cache_globals.map.stream ? custom_edition_cache_globals.map_path : NULL;
}

boolean custom_edition_map_file_present(
	char const *map_name)
{
	char path[MAP_PATH_SIZE];

	return custom_edition_map_path(map_name, path);
}

unsigned long custom_edition_map_version(
	char const *level_name)
{
	char path[MAP_PATH_SIZE];
	unsigned long version = 0;

	if (map_share_level_name_version(level_name, &version))
		return version;
	if (!custom_edition_map_path(level_name, path) || !map_share_map_version(path, &version))
		return 0;

	return version;
}

/* The join dialog fits four lines above Continue. Leave one for the
host's reply and keep long file names from running into the border. */
static void join_map_message(char *message, long size, char const *name, char const *problem, char const *action)
{
	long length = (long)strlen(name);

	if (length > 16)
		snprintf(message, size, "%s\r%.7s...%s.map\r%s", problem, name, name + length - 6, action);
	else
		snprintf(message, size, "%s\r%s.map\r%s", problem, name, action);
}

boolean custom_edition_cache_present(
	char const *level_name,
	unsigned long version,
	char *message,
	long message_size)
{
	char const *name = tag_name_strip_path(level_name);
	boolean is_spv3_level;
	boolean is_yelo_level;
	char path[MAP_PATH_SIZE];
	char resource_path[MAP_PATH_SIZE];
	struct custom_edition_file file;
	struct cache_file_identity identity;
	enum cache_file_status status = _cache_file_status_read_failed;
	uint32_t needed = 0;
	short type;

	{
		char const *dir = custom_edition_level_split(level_name, NULL);
		is_spv3_level = (dir != NULL && !strcmp(dir, SPV3_MAP_DIRECTORY));
		is_yelo_level = (dir != NULL && !strcmp(dir, YELO_MAP_DIRECTORY));
	}

	/* (another version's tags are not the host's: the objects the host sends
	would be other things here) */
	if (version ? !custom_edition_map_find_version(level_name, version, path) :
		!custom_edition_map_path(level_name, path))
	{
		if (version && custom_edition_map_named(level_name, path))
		{
			error(_error_silent, "custom edition: '%s' is another version of the host's map (the host's %08lx)", path,
				version);
			join_map_message(message, message_size, name, "Different map version", "Get the host's version.");
			return FALSE;
		}
		join_map_message(message, message_size, name, "Missing map",
			is_spv3_level ? "Copy to spv34_maps." : (is_yelo_level ? "Copy to yelo_maps." : "Copy to custom_maps."));
		return FALSE;
	}
	if (!halo_custom_edition_tag_cache())
	{
		error(_error_silent, "custom edition: the map '%s' cannot be played: %s", level_name,
			custom_edition_unavailable_reason());
		join_map_message(message, message_size, name, "Custom Edition unavailable", "See debug.txt for details.");
		return FALSE;
	}
	if (custom_edition_file_open(&file, path))
	{
		status = cache_file_identify(&file.source, &identity);
		/* (the resource maps the map's tags are read from: those its tag
		index says it holds tags in) */
		if (status == _cache_file_status_ok && cache_file_format_is_custom_edition_family(identity.format) &&
			cache_file_resource_maps_needed(&file.source, &needed) != _cache_file_status_ok)
		{
			needed = (1u << _resource_map_bitmaps) | (1u << _resource_map_sounds) | (1u << _resource_map_locale);
		}
		custom_edition_file_close(&file);
	}
	if (status != _cache_file_status_ok || !cache_file_format_is_custom_edition_family(identity.format))
	{
		error(_error_silent, "custom edition: '%s' cannot be played: %s", path,
			status != _cache_file_status_ok ? cache_file_status_describe(status) :
			"it is not a Halo Custom Edition cache");
		join_map_message(message, message_size, name, "Can't load this map", "See debug.txt for details.");
		return FALSE;
	}
	for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
	{
		char const *resource_name = resource_map_type_describe((enum resource_map_type)type);

		if ((needed & (1u << type)) &&
			!custom_edition_resource_map_path_for_map_mod(path, identity.mod_name, (enum resource_map_type)type, resource_path))
		{
			error(_error_silent, "custom edition: the map '%s' needs %s.map, which no maps folder has", level_name,
				resource_name);
			join_map_message(message, message_size, resource_name, "Missing resource map",
				is_spv3_level ? "Copy to spv34_maps." : (is_yelo_level ? "Copy to yelo_maps." : "Copy to custom_maps."));
			return FALSE;
		}
	}

	return TRUE;
}

boolean custom_edition_cache_playable(
	char const *level_name)
{
	struct cache_file_identity identity;

	return custom_edition_level_name(level_name) && custom_edition_cache_identify(level_name, &identity);
}

boolean custom_edition_cache_map_info(
	char const *map_name,
	boolean *campaign,
	unsigned long *file_size,
	unsigned long *checksum)
{
	struct cache_file_identity identity;

	if (!custom_edition_cache_identify(map_name, &identity) ||
		(identity.scenario_type != _scenario_type_solo && identity.scenario_type != _scenario_type_multiplayer))
		return FALSE;
	*campaign = identity.scenario_type == _scenario_type_solo;
	*file_size = identity.file_size;
	*checksum = identity.checksum;
	return TRUE;
}

struct cache_file_tag_header *custom_edition_cache_tags_load(
	char const *map_name,
	void *header)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	uint8_t *tag_cache = halo_custom_edition_tag_cache();
	struct custom_edition_load_report report;
	struct cache_file_source source;
	struct cache_file_identity identity;
	char path[MAP_PATH_SIZE];
	enum cache_file_status status;
	enum cache_file_status resource_status[NUMBER_OF_RESOURCE_MAP_TYPES] = { _cache_file_status_ok };
	short type;

	assert(!globals->tags_loaded);
	globals->last_load_error[0] = '\0';
	custom_edition_load_begin();
	map_loading_begin(FALSE, modern_shadows_requested_mode());
	if (!tag_cache)
	{
		char const *reason = custom_edition_unavailable_reason();
		error(_error_silent, "custom edition: cannot load the map '%s': %s", map_name, reason);
		snprintf(globals->last_load_error, sizeof(globals->last_load_error), "%s", reason);
		custom_edition_load_refuse("Custom Edition is unavailable. Check game.custom_edition and debug.txt.");
		return NULL;
	}
	if (!custom_edition_map_path(map_name, path) || !custom_edition_file_open(&globals->map, path))
	{
		error(_error_silent, "custom edition: cannot open the map '%s' (it is looked for in the custom_maps folder)",
			map_name);
		snprintf(globals->last_load_error, sizeof(globals->last_load_error),
			"Map file could not be opened (see debug.txt).");
		custom_edition_load_refuse("Could not open this file. Check that it is in custom_maps.");
		return NULL;
	}
	strcpy(globals->map_path, path);
	status = cache_file_identify(&globals->map.source, &identity);
	if (status == _cache_file_status_ok)
	{
		if (!cache_file_format_is_custom_edition_family(identity.format))
			status = _cache_file_status_unsupported_version;
		else if (identity.file_size > COMBINED_DECODED_OFFSET)
			status = _cache_file_status_file_too_large;
		else if (!globals->map.source.read(globals->map.source.context, 0, CACHE_FILE_HEADER_BYTES, header))
			status = _cache_file_status_read_failed;
	}
	if (status != _cache_file_status_ok)
	{
		custom_edition_cache_error(status, _resource_map_none);
		error(_error_silent, "custom edition: '%s' is not a loadable cache (%s)", path, cache_file_status_describe(status));
		snprintf(globals->last_load_error, sizeof(globals->last_load_error),
			"Not a loadable Custom Edition cache: %s.", cache_file_status_describe(status));
		custom_edition_cache_files_close();
		return NULL;
	}
	{
		unsigned long cap = halo_custom_edition_tag_cache_capacity();
		unsigned long commit_bytes = opensauce_cache_commit_bytes(&identity, path, cap);

		if (!commit_bytes || commit_bytes > cap || commit_bytes > CUSTOM_EDITION_TAG_CACHE_BYTES)
		{
			error(_error_silent, "custom edition: tag cache capacity %lu too small for '%s'",
				(unsigned long)cap, path);
			snprintf(globals->last_load_error, sizeof(globals->last_load_error),
				"Tag cache capacity is too small for this map (see debug.txt).");
			custom_edition_cache_files_close();
			return NULL;
		}
		globals->tag_cache_bytes = (uint32_t)commit_bytes;
	}
	/* (the length the loader went by: the whole file's where Invader left 0) */
	{
		uint32_t file_length = identity.file_length;

		memcpy((byte *)header + CACHE_FILE_HEADER_FILE_LENGTH_OFFSET, &file_length, sizeof(file_length));
	}
	error(_error_silent, "custom edition: loading '%s' (build %s)", path, identity.build);

	for (type = _resource_map_bitmaps; type < NUMBER_OF_RESOURCE_MAP_TYPES; type++)
	{
		char resource_path[MAP_PATH_SIZE];

		if (!custom_edition_resource_map_open_for_map(path, identity.mod_name, type, &globals->resource_files[type], resource_path))
		{
			error(_error_silent, "custom edition: no resource map '%s'", resource_path);
			continue;
		}
		status = resource_map_open(
			&globals->resource_files[type].source,
			(enum resource_map_type)type,
			&globals->resource_map_storage[type]);
		if (status != _cache_file_status_ok)
		{
			/* (the map may never need this resource) */
			resource_status[type] = status;
			error(_error_silent, "custom edition: resource map '%s': %s", resource_path, cache_file_status_describe(status));
			custom_edition_file_close(&globals->resource_files[type]);
			continue;
		}
		globals->resource_maps[type] = &globals->resource_map_storage[type];
	}


	source = globals->map.source;
	source.read = custom_edition_loading_read;
	status = custom_edition_cache_load_ex(
		&source,
		globals->resource_maps,
		NULL,
		tag_cache,
		globals->tag_cache_bytes,
		&report);
	if (status != _cache_file_status_ok)
	{
		if (status == _cache_file_status_missing_resource_map &&
			resource_status[report.problem_resource] != _cache_file_status_ok)
			status = resource_status[report.problem_resource];
		error(
			_error_silent,
			"custom edition: cannot load '%s': %s (tag %ld, 0x%08lX)",
			path,
			cache_file_status_describe(status),
			(long)report.problem_tag_index,
			(unsigned long)report.problem_location);
		if (status == _cache_file_status_missing_resource_map)
		{
			snprintf(globals->last_load_error, sizeof(globals->last_load_error),
				"Missing Custom Edition resource map (bitmaps.map, sounds.map, or loc.map). Copy them into custom_maps or yelo_maps.");
		}
		else if (status == _cache_file_status_missing_resource_item)
		{
			snprintf(globals->last_load_error, sizeof(globals->last_load_error),
				"A tag entry is missing from bitmaps.map, sounds.map, or loc.map. Ensure matching Custom Edition resource maps are installed (see debug.txt).");
		}
		else
		{
			snprintf(globals->last_load_error, sizeof(globals->last_load_error),
				"Could not load map: %s (see debug.txt).", cache_file_status_describe(status));
		}
		custom_edition_cache_error(status, report.problem_resource);
		custom_edition_cache_files_close();
		return NULL;
	}
	custom_edition_cache_report_log(&report);
	map_loading_conversion(.15f);
	if (!custom_edition_cache_tags_convert(tag_cache, &report, &identity, path))
	{
		error(_error_silent, "custom edition: cannot run '%s'", path);
		snprintf(globals->last_load_error, sizeof(globals->last_load_error),
			"Map tags failed validation or conversion (see debug.txt).");
		custom_edition_cache_tags_unload();
		return NULL;
	}
	globals->tag_cache = tag_cache;
	globals->loaded_bytes = report.tag_data_bytes + report.resource_tag_bytes;
	globals->tag_cache_bytes = report.tag_cache_bytes;
	globals->file_length = report.identity.file_length;
	globals->tags_loaded = TRUE;

	return (struct cache_file_tag_header *)tag_cache;
}

boolean custom_edition_cache_stock_tag(
	long tag_index)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;

	return globals->tags_loaded && tag_index != NONE &&
		custom_edition_cache_tag_in_resource_map(globals->tag_cache, globals->loaded_bytes,
			(int32_t)DATUM_INDEX_TO_ABSOLUTE_INDEX(tag_index));
}

boolean custom_edition_structure_bsp_reference_valid(
	struct scenario_structure_bsp_reference const *reference)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	unsigned long address = (unsigned long)reference->base_address;
	unsigned long top = CUSTOM_EDITION_TAG_CACHE_ADDRESS + globals->tag_cache_bytes;

	/* (in the map's cache data, read to the top of its tag cache, above its
	tags, as its loader found them) */
	if (!globals->tags_loaded ||
		reference->file_offset < CACHE_FILE_HEADER_BYTES ||
		reference->file_size < 0x18 ||
		(unsigned long)reference->file_offset > globals->file_length ||
		(unsigned long)reference->file_size > globals->file_length - (unsigned long)reference->file_offset ||
		address < CUSTOM_EDITION_TAG_CACHE_ADDRESS + globals->loaded_bytes ||
		address > top ||
		(unsigned long)reference->file_size > top - address)
	{
		error(_error_silent, "custom edition: a structure bsp's %08lx bytes at %08lx would load to %08lx, outside its tag cache",
			(unsigned long)reference->file_size, (unsigned long)reference->file_offset, address);
		return FALSE;
	}

	return TRUE;
}

boolean custom_edition_cache_tags_loaded(
	void)
{
	return custom_edition_cache_globals.tags_loaded;
}

unsigned long custom_edition_cache_loaded_bytes(
	void)
{
	return custom_edition_cache_globals.tags_loaded ?
		(unsigned long)custom_edition_cache_globals.loaded_bytes : 0UL;
}

boolean custom_edition_cache_spv3_loaded(
	void)
{
	return opensauce_cache_spv3_loaded();
}

boolean custom_edition_cache_relies_on(
	short behaviour)
{
	return custom_edition_cache_globals.tags_loaded &&
		behaviour >= 0 && behaviour < NUMBER_OF_CUSTOM_EDITION_BEHAVIOURS &&
		((custom_edition_cache_globals.behaviours >> behaviour) & 1);
}

void custom_edition_cache_tags_unload(
	void)
{
	/* the structure BSP goes first, as scenario_structure_bsp_unload would
	have released it */
	custom_edition_structure_bsp_unload();
	cache_subengine_deactivate();
	custom_edition_sounds_dispose();
	custom_edition_models_dispose();
	custom_edition_bitmaps_dispose();
	custom_edition_cache_files_close();
	while (custom_edition_cache_globals.jets)
	{
		struct custom_edition_jet *jet = custom_edition_cache_globals.jets;

		custom_edition_cache_globals.jets = jet->next;
		free(jet);
	}
	custom_edition_cache_globals.tags_loaded = FALSE;
	custom_edition_cache_globals.behaviours = 0;
	custom_edition_cache_globals.tag_cache = NULL;
	custom_edition_cache_globals.loaded_bytes = 0;

	return;
}

struct resource_map const *custom_edition_cache_bitmap_resources(void)
{
	return custom_edition_cache_tags_loaded() ?
		custom_edition_cache_globals.resource_maps[_resource_map_bitmaps] : NULL;
}

static struct custom_edition_virtual_extent const *custom_edition_extent_find(
	struct custom_edition_cache_globals const *globals,
	uint32_t virtual_offset)
{
	uint32_t idx;

	if (virtual_offset < COMBINED_TOKEN_BASE)
		return NULL;
	idx = virtual_offset - COMBINED_TOKEN_BASE;
	return idx < globals->extent_count ? &globals->extents[idx] : NULL;
}

void custom_edition_cache_read(
	long tag_index,
	long offset,
	long size,
	void *buffer)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	struct custom_edition_file *file;
	uint64_t file_offset;
	long read_bytes;
	boolean read;

	if ((unsigned long)offset >= COMBINED_TOKEN_BASE)
	{
		struct custom_edition_virtual_extent const *ext =
			custom_edition_extent_find(globals, (uint32_t)offset);
		if (!ext || size < 0 || (uint32_t)size > ext->size)
		{
			error(_error_silent, "custom edition: resource token miss at 0x%08lX (0x%lX bytes)",
				(unsigned long)offset, (unsigned long)size);
			if (size > 0)
				csmemset(buffer, 0, size);
			return;
		}
		file = &globals->resource_files[ext->resource_type];
		file_offset = ext->file_offset;
	}
	else if ((unsigned long)offset >= COMBINED_DECODED_OFFSET)
	{
		if (!custom_edition_sounds_read((long)((unsigned long)offset - COMBINED_DECODED_OFFSET), size, buffer))
			csmemset(buffer, 0, size);
		return;
	}
	else
	{
		file = &globals->map;
		file_offset = (uint64_t)(unsigned long)offset;
	}

	/* the game reads its map from its main thread only (scenario and
	structure BSP loading, the texture and sound caches), so the streams and
	the staging buffer need no lock */
	read = file->stream && size >= 0;
	for (read_bytes = 0; read && read_bytes < size; read_bytes += READ_STAGING_BYTES)
	{
		long chunk_bytes = MIN(size - read_bytes, READ_STAGING_BYTES);

		read = file->source.read(file->source.context, file_offset + (uint64_t)read_bytes, (uint32_t)chunk_bytes, globals->read_staging);
		if (read)
		{
			csmemcpy((byte *)buffer + read_bytes, globals->read_staging, chunk_bytes);
		}
	}
	if (!read)
	{
		/* the loader checked every range the tags give, so this is an I/O
		failure: the reader gets zeros rather than whatever was there */
		error(_error_silent, "custom edition: cannot read 0x%lX bytes at 0x%08lX", (unsigned long)size, (unsigned long)offset);
		if (size > 0)
		{
			csmemset(buffer, 0, size);
		}
	}
	else if (tag_index != NONE)
	{
		custom_edition_bitmap_pixels_arrived(globals->tag_cache, globals->loaded_bytes, tag_index, offset, buffer);
	}

	return;
}

boolean custom_edition_cache_read_raw(
	long offset,
	long size,
	void *buffer)
{
	struct custom_edition_cache_globals *globals = &custom_edition_cache_globals;
	struct custom_edition_file *file;
	uint64_t file_offset;

	if (!globals->tags_loaded || !buffer || size < 0)
		return FALSE;

	if ((unsigned long)offset >= COMBINED_TOKEN_BASE)
	{
		struct custom_edition_virtual_extent const *ext =
			custom_edition_extent_find(globals, (uint32_t)offset);

		if (!ext || (uint32_t)size > ext->size)
			return FALSE;
		file = &globals->resource_files[ext->resource_type];
		file_offset = ext->file_offset;
	}
	else if ((unsigned long)offset >= COMBINED_DECODED_OFFSET)
	{
		return FALSE;
	}
	else
	{
		file = &globals->map;
		file_offset = (uint64_t)(unsigned long)offset;
	}

	if (!file->stream)
		return FALSE;
	if (size == 0)
		return TRUE;

	return file->source.read(file->source.context, file_offset, (uint32_t)size, buffer) != 0;
}

char const *custom_edition_cache_last_error(
	void)
{
	return custom_edition_cache_globals.last_load_error;
}
