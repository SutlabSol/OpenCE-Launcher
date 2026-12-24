"""Offline tests for tools/spv3_manifest.py and port/linux/src/spv3_content_update.c.

Verifies Python RFC 8032 Ed25519 signing <-> C Monocypher Ed25519 verification,
path/repo/tag/asset validation, incremental hash caching, raw & deflate updates,
and corrupt-download rollback with zero network access.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
MANIFEST_TOOL = ROOT / "tools/spv3_manifest.py"
SRC = ROOT / "port/linux/src"


def find_clang():
    for candidate in (shutil.which("clang"), r"C:\Program Files\LLVM\bin\clang.exe"):
        if candidate and Path(candidate).is_file():
            return candidate
    return None


def _run_tool(*args):
    return subprocess.run(
        [sys.executable, str(MANIFEST_TOOL), *args],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )


def test_manifest_tool_keygen_build_verify_and_reject(tmp_path):
    key = tmp_path / "test.key"
    r = _run_tool("keygen", "--out", str(key))
    assert r.returncode == 0, r.stderr
    pub = r.stdout.strip()
    assert pub.startswith("ed25519:") and len(pub) == 72

    stage = tmp_path / "stage"
    (stage / "sub").mkdir(parents=True)
    (stage / "alpha.txt").write_bytes(b"hello alpha\n")
    (stage / "sub" / "beta.bin").write_bytes(b"B" * 2048)

    out = tmp_path / "rel"
    r = _run_tool("build", "--source-dir", str(stage), "--revision", "r1",
                  "--key", str(key), "--out-dir", str(out), "--compress")
    assert r.returncode == 0, r.stderr
    assert (out / "manifest.json").is_file()
    assert (out / "manifest.json.sig").is_file()
    assert (out / "alpha.txt.zraw").is_file()
    assert (out / "sub__beta.bin.zraw").is_file()

    r = _run_tool("verify", "--manifest", str(out / "manifest.json"),
                  "--sig", str(out / "manifest.json.sig"), "--pubkey", pub)
    assert r.returncode == 0, r.stderr

    # Tampered manifest must fail signature verification
    bad_man = tmp_path / "bad_manifest.json"
    bad_man.write_bytes((out / "manifest.json").read_bytes() + b" ")
    r = _run_tool("verify", "--manifest", str(bad_man),
                  "--sig", str(out / "manifest.json.sig"), "--pubkey", pub)
    assert r.returncode != 0


C_DRIVER = r"""
#include "spv3_content_update.h"
#include "update.h"
#include "posix.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include "pthread.h"
static DWORD WINAPI cu_test_thread_proc(LPVOID p)
{
    void **pair = (void **)p;
    void *(*fn)(void *) = (void *(*)(void *))pair[0];
    void *arg = pair[1];
    free(pair);
    fn(arg);
    return 0;
}
int pthread_mutex_lock(pthread_mutex_t *m)
{
    if (!m->section)
    {
        HANDLE h = CreateMutexW(NULL, FALSE, NULL);
        if (InterlockedCompareExchangePointer((PVOID *)&m->section, h, NULL) != NULL)
            CloseHandle(h);
    }
    return WaitForSingleObject((HANDLE)m->section, INFINITE) == WAIT_OBJECT_0 ? 0 : -1;
}
int pthread_mutex_unlock(pthread_mutex_t *m)
{
    return m->section && ReleaseMutex((HANDLE)m->section) ? 0 : -1;
}
int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    void **pair = (void **)malloc(sizeof(void *) * 2);
    HANDLE h;
    (void)a;
    if (!pair) return -1;
    pair[0] = (void *)fn;
    pair[1] = arg;
    h = CreateThread(NULL, 0, cu_test_thread_proc, pair, 0, NULL);
    if (!h) { free(pair); return -1; }
    *t = (pthread_t)(size_t)h;
    return 0;
}
int pthread_detach(pthread_t t)
{
    return t ? (CloseHandle((HANDLE)(size_t)t) ? 0 : -1) : 0;
}
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static char g_repo[128];
static char g_pubkey[128];
static char g_spv3_dir[512];
static char g_mock_root[512];
static char g_mock_tag[64];
static int g_download_calls;
static int g_corrupt_next_asset;
static char g_last_dl_asset[160];

const char *config_string(const char *key)
{
    if (strcmp(key, "spv3.content_repo") == 0) return g_repo;
    if (strcmp(key, "spv3.content_pubkey") == 0) return g_pubkey;
    return "";
}

int platform_has_spv3_maps(const char *data_root, char *resolved_dir, int cap)
{
    (void)data_root;
    if (resolved_dir && cap > 0)
        snprintf(resolved_dir, (size_t)cap, "%s", g_spv3_dir);
    return 1;
}

FILE *platform_fopen64(const char *host_path, const char *mode)
{
    return fopen(host_path, mode);
}

int posix_stat(const char *path, struct posix_file_information *info)
{
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data;
    ULARGE_INTEGER sz, ft;
    memset(info, 0, sizeof(*info));
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data)) return -1;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) info->flags |= _posix_file_is_directory;
    sz.HighPart = data.nFileSizeHigh;
    sz.LowPart = data.nFileSizeLow;
    info->size_low = (posix_ulong)(sz.QuadPart & 0xFFFFFFFFULL);
    info->size_high = (posix_ulong)(sz.QuadPart >> 32);
    ft.HighPart = data.ftLastWriteTime.dwHighDateTime;
    ft.LowPart = data.ftLastWriteTime.dwLowDateTime;
    if (ft.QuadPart >= 116444736000000000ULL)
        info->modification_seconds = (posix_ulong)((ft.QuadPart - 116444736000000000ULL) / 10000000ULL);
    return 0;
#else
    struct stat st;
    memset(info, 0, sizeof(*info));
    if (stat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) info->flags |= _posix_file_is_directory;
    info->size_low = (posix_ulong)((unsigned long long)st.st_size & 0xFFFFFFFFULL);
    info->size_high = (posix_ulong)((unsigned long long)st.st_size >> 32);
    info->modification_seconds = (posix_ulong)st.st_mtime;
    return 0;
#endif
}

int posix_make_directory(const char *path)
{
#ifdef _WIN32
    return CreateDirectoryA(path, NULL) ? 0 : -1;
#else
    return mkdir(path, 0755);
#endif
}

void update_delete_file(const char *path)
{
    remove(path);
}

int update_replace_file(const char *path, const char *new_path, const char *old_path, int restoring)
{
    int existed = 0;
    FILE *probe;
    (void)restoring;
    remove(old_path);
    probe = fopen(path, "rb");
    if (probe) { fclose(probe); existed = 1; }
    if (existed && rename(path, old_path) != 0) return 0;
    if (rename(new_path, path) != 0)
    {
        if (existed) rename(old_path, path);
        return 0;
    }
    return 1;
}

static int copy_file(const char *src, const char *dst, int corrupt)
{
    FILE *fin = fopen(src, "rb");
    FILE *fout;
    unsigned char buf[4096];
    size_t n;
    int first = 1;
    if (!fin) return 0;
    fout = fopen(dst, "wb");
    if (!fout) { fclose(fin); return 0; }
    while ((n = fread(buf, 1, sizeof(buf), fin)) > 0)
    {
        if (corrupt && first) { buf[0] ^= 0xFF; first = 0; }
        if (fwrite(buf, 1, n, fout) != n) { fclose(fin); fclose(fout); return 0; }
    }
    fclose(fin);
    return fclose(fout) == 0;
}

int update_download(const char *url, const char *path, unsigned long long maximum,
    update_progress_proc progress, void *context, char *error, int error_size)
{
    char src[768];
    const char *slash;
    (void)maximum; (void)progress; (void)context;
    g_download_calls++;
    if (strstr(url, "/releases/latest") != NULL)
    {
        FILE *f = fopen(path, "wb");
        if (!f) { snprintf(error, (size_t)error_size, "open failed"); return 0; }
        fprintf(f, "{\"tag_name\":\"%s\"}\n", g_mock_tag);
        fclose(f);
        return 1;
    }
    slash = strrchr(url, '/');
    if (!slash || !slash[1]) { snprintf(error, (size_t)error_size, "bad url"); return 0; }
    snprintf(g_last_dl_asset, sizeof(g_last_dl_asset), "%s", slash + 1);
    snprintf(src, sizeof(src), "%s/%s", g_mock_root, slash + 1);
    if (!copy_file(src, path, g_corrupt_next_asset && strcmp(slash + 1, "manifest.json") != 0 && strcmp(slash + 1, "manifest.json.sig") != 0))
    {
        snprintf(error, (size_t)error_size, "not found: %s", src);
        return 0;
    }
    if (g_corrupt_next_asset && strcmp(slash + 1, "manifest.json") != 0 && strcmp(slash + 1, "manifest.json.sig") != 0)
        g_corrupt_next_asset = 0;
    return 1;
}

static void wait_done(struct spv3_content_update_status *st)
{
    int i;
    for (i = 0; i < 5000; i++)
    {
        spv3_content_poll(st);
        if (st->state != SPV3_UPDATE_CHECKING && st->state != SPV3_UPDATE_DOWNLOADING)
            return;
#ifdef _WIN32
        Sleep(2);
#else
        usleep(2000);
#endif
    }
}

#define ASSERT(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(int argc, char **argv)
{
    struct spv3_content_update_status st;
    unsigned char pub[32];
    char pbuf[768];
    FILE *f;
    char tmp[128];
    size_t n;

    ASSERT(argc == 6);
    snprintf(g_repo, sizeof(g_repo), "SutlabSol/test-content");
    snprintf(g_pubkey, sizeof(g_pubkey), "%s", argv[1]);
    snprintf(g_spv3_dir, sizeof(g_spv3_dir), "%s", argv[2]);
    snprintf(g_mock_root, sizeof(g_mock_root), "%s", argv[3]);
    snprintf(g_mock_tag, sizeof(g_mock_tag), "r1");

    /* Validation checks */
    ASSERT(spv3_content_repo_valid("owner/repo"));
    ASSERT(!spv3_content_repo_valid("owner/../evil"));
    ASSERT(!spv3_content_repo_valid("onlyone"));
    ASSERT(spv3_content_tag_valid("spv34-r1.0"));
    ASSERT(!spv3_content_tag_valid("../r1"));
    ASSERT(spv3_content_asset_valid("sub__a.bin.zraw"));
    ASSERT(!spv3_content_asset_valid("a/b"));
    ASSERT(spv3_content_rel_path_valid("maps/ui.yelo"));
    ASSERT(!spv3_content_rel_path_valid("../escape.txt"));
    ASSERT(!spv3_content_rel_path_valid("/abs.txt"));
    ASSERT(!spv3_content_rel_path_valid("a\\b.txt"));
    ASSERT(!spv3_content_rel_path_valid("C:foo.txt"));
    ASSERT(!spv3_content_rel_path_valid("foo.part"));
    ASSERT(!spv3_content_rel_path_valid("spv34_hashes.txt"));
    ASSERT(spv3_content_pubkey_parse(g_pubkey, pub));

    /* Check & apply r1 (raw + nested) */
    g_download_calls = 0;
    ASSERT(spv3_content_check_start("root"));
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_AVAILABLE);
    ASSERT(st.files_to_update == 2);
    ASSERT(spv3_content_apply_start());
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_DONE);
    ASSERT(st.files_done == 2);

    snprintf(pbuf, sizeof(pbuf), "%s/alpha.txt", g_spv3_dir);
    f = fopen(pbuf, "rb"); ASSERT(f != NULL);
    n = fread(tmp, 1, sizeof(tmp) - 1, f); fclose(f); tmp[n] = '\0';
    ASSERT(strcmp(tmp, "alpha v1\n") == 0);

    /* Second check on unchanged r1: UP_TO_DATE, 0 file downloads (only 3 metadata fetches) */
    g_download_calls = 0;
    ASSERT(spv3_content_check_start("root"));
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_UP_TO_DATE);
    ASSERT(st.files_to_update == 0);
    ASSERT(g_download_calls == 3);

    /* Switch to r2 where ONLY alpha.txt changed (deflate) */
    snprintf(g_mock_root, sizeof(g_mock_root), "%s", argv[4]);
    snprintf(g_mock_tag, sizeof(g_mock_tag), "r2");
    g_download_calls = 0;
    ASSERT(spv3_content_check_start("root"));
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_AVAILABLE);
    ASSERT(st.files_to_update == 1);

    /* Corrupt download must fail SHA-256 and preserve alpha v1 */
    g_corrupt_next_asset = 1;
    ASSERT(spv3_content_apply_start());
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_ERROR);
    snprintf(pbuf, sizeof(pbuf), "%s/alpha.txt", g_spv3_dir);
    f = fopen(pbuf, "rb"); ASSERT(f != NULL);
    n = fread(tmp, 1, sizeof(tmp) - 1, f); fclose(f); tmp[n] = '\0';
    ASSERT(strcmp(tmp, "alpha v1\n") == 0);

    /* Retry cleanly -> alpha v2 installed */
    ASSERT(spv3_content_check_start("root"));
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_AVAILABLE);
    ASSERT(spv3_content_apply_start());
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_DONE);
    ASSERT(st.files_done == 1);
    f = fopen(pbuf, "rb"); ASSERT(f != NULL);
    n = fread(tmp, 1, sizeof(tmp) - 1, f); fclose(f); tmp[n] = '\0';
    ASSERT(strcmp(tmp, "alpha v2 updated!\n") == 0);

    /* Tampered manifest signature must fail check */
    snprintf(g_mock_root, sizeof(g_mock_root), "%s", argv[5]);
    ASSERT(spv3_content_check_start("root"));
    wait_done(&st);
    ASSERT(st.state == SPV3_UPDATE_ERROR);

    printf("ALL CONTENT UPDATE TESTS PASSED\n");
    return 0;
}
"""


def test_content_update_c_end_to_end(tmp_path):
    clang = find_clang()
    if not clang:
        pytest.skip("clang is required")

    key = tmp_path / "k.key"
    pub = _run_tool("keygen", "--out", str(key)).stdout.strip()
    assert pub.startswith("ed25519:")

    # r1 (raw)
    s1 = tmp_path / "s1"
    (s1 / "sub").mkdir(parents=True)
    (s1 / "alpha.txt").write_bytes(b"alpha v1\n")
    (s1 / "sub" / "beta.bin").write_bytes(b"B" * 4096)
    r1 = tmp_path / "r1"
    assert _run_tool("build", "--source-dir", str(s1), "--revision", "r1",
                     "--key", str(key), "--out-dir", str(r1)).returncode == 0

    # r2 (compressed; only alpha.txt changed)
    s2 = tmp_path / "s2"
    (s2 / "sub").mkdir(parents=True)
    (s2 / "alpha.txt").write_bytes(b"alpha v2 updated!\n")
    (s2 / "sub" / "beta.bin").write_bytes(b"B" * 4096)
    r2 = tmp_path / "r2"
    assert _run_tool("build", "--source-dir", str(s2), "--revision", "r2",
                     "--key", str(key), "--out-dir", str(r2), "--compress").returncode == 0

    # r3 (tampered manifest.json)
    r3 = tmp_path / "r3"
    shutil.copytree(r2, r3)
    (r3 / "manifest.json").write_bytes((r3 / "manifest.json").read_bytes() + b" ")

    inst = tmp_path / "spv34_maps"
    inst.mkdir()

    driver_c = tmp_path / "driver.c"
    driver_c.write_text(C_DRIVER, encoding="utf-8")

    # Gather real OpenCE sources
    zlib_dir = ROOT / "port/third_party/zlib"
    zlib_srcs = [
        zlib_dir / "adler32.c", zlib_dir / "crc32.c", zlib_dir / "inffast.c",
        zlib_dir / "inflate.c", zlib_dir / "inftrees.c", zlib_dir / "zutil.c",
    ]
    core_srcs = [
        SRC / "spv3_content_update.c",
        SRC / "spv3_inflate.c",
        SRC / "server_json.c",
        SRC / "sha256.c",
        ROOT / "port/third_party/monocypher/monocypher.c",
        ROOT / "port/third_party/monocypher/monocypher-ed25519.c",
        driver_c,
    ]
    # Provide minimal p2p_ed25519_verify wrapper using real monocypher
    p2p_stub = tmp_path / "p2p_stub.c"
    p2p_stub.write_text(
        '#include "monocypher-ed25519.h"\n'
        'int p2p_ed25519_verify(const unsigned char *pk, const void *msg, int sz, const unsigned char *sig) {\n'
        '    return crypto_ed25519_check(sig, pk, (const unsigned char *)msg, (size_t)sz) == 0;\n'
        '}\n',
        encoding="utf-8",
    )
    (tmp_path / "launchpad_bridge.h").write_text(
        'int platform_has_spv3_maps(const char *data_root, char *resolved_dir, int cap);\n',
        encoding="utf-8",
    )

    target_flags = ["--target=i686-pc-windows-msvc", "-D_CRT_SECURE_NO_WARNINGS", "-D_CRT_NONSTDC_NO_WARNINGS"] if sys.platform == "win32" else []
    includes = [
        f"-I{tmp_path}",
        f"-I{SRC}",
        f"-I{ROOT / 'port/third_party/monocypher'}",
        f"-I{ROOT / 'port/third_party/jsmn'}",
        f"-I{zlib_dir}",
    ]
    if sys.platform == "win32":
        includes.append(f"-I{ROOT / 'port/windows/include/posix'}")
        includes.append(f"-I{ROOT / 'port/windows/include'}")

    obj_dir = tmp_path / "obj"
    obj_dir.mkdir()
    objs = []

    for z in zlib_srcs:
        o = obj_dir / (z.name + ".o")
        r = subprocess.run([clang, "-c", str(z), "-o", str(o), "-DZ_PREFIX", "-w", *includes, *target_flags],
                           cwd=ROOT, capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        objs.append(str(o))

    for s in [*core_srcs, p2p_stub]:
        o = obj_dir / (s.name + ".o")
        extra = ["-w"] if s.parent.name == "monocypher" else [
            "-std=gnu89", "-DSPV3_CONTENT_UPDATE_STANDALONE_TEST",
            "-Wall", "-Wextra", "-Wno-unused-parameter",
        ]
        r = subprocess.run([clang, "-c", str(s), "-o", str(o), *extra, *includes, *target_flags],
                           cwd=ROOT, capture_output=True, text=True)
        assert r.returncode == 0, f"{s.name}:\n{r.stderr}"
        objs.append(str(o))

    exe = tmp_path / ("cu_test.exe" if sys.platform == "win32" else "cu_test")
    link = ["-fuse-ld=lld", "-lkernel32"] if sys.platform == "win32" else ["-lpthread"]
    r = subprocess.run([clang, *objs, "-o", str(exe), *target_flags, *link],
                       cwd=ROOT, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr

    r = subprocess.run([str(exe), pub, str(inst), str(r1), str(r2), str(r3)],
                       cwd=ROOT, capture_output=True, text=True)
    assert r.returncode == 0, f"stdout:\n{r.stdout}\nstderr:\n{r.stderr}"
    assert "ALL CONTENT UPDATE TESTS PASSED" in r.stdout
