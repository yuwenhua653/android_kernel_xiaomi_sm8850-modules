#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check that a shared extended-map bank cannot change a later bank's policy."""

import os
from pathlib import Path
import subprocess
import tempfile

dsp = Path(__file__).resolve().parents[1] / "dsp"
src = (dsp / "fastrpc.c").read_text()
start = src.index("static struct fastrpc_pool_ctx *fastrpc_session_alloc(")
alloc = src[start:src.index("\n}", start) + 2]
header = (dsp / "fastrpc_shared.h").read_text()
start = header.index("enum fastrpc_cb_pd_types {")
pd = header[start:header.index("};", start) + 2]
code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#define spin_lock_irqsave(lock, flags) ((flags) = 0)
#define spin_unlock_irqrestore(lock, flags) ((void)(flags))
#define DEFAULT_SMMU_IDX 0
struct fastrpc_pool_ctx {
    int pd_type, smmucount, usecount;
    bool secure, sharedcb;
    struct { bool valid; } smmucb[1];
};
struct fastrpc_channel_ctx {
    bool dev, pd_type;
    int sesscount;
    struct fastrpc_pool_ctx session[50];
};
struct fastrpc_user {
    struct fastrpc_channel_ctx *cctx;
    struct fastrpc_pool_ctx *sctx;
    bool sharedcb;
};
static struct { bool is_trusted_vm; } g_frpc;
""" + pd + "\n" + alloc + r"""
static void add(struct fastrpc_channel_ctx *c, int type, int pooled,
                bool secure, bool shared)
{
    struct fastrpc_pool_ctx *s = &c->session[c->sesscount++];
    s->pd_type = type;
    s->smmucount = pooled;
    s->smmucb[0].valid = true;
    s->secure = secure;
    s->sharedcb = shared;
}
static void check(int reverse)
{
    struct fastrpc_channel_ctx c = {.dev = true, .pd_type = true};
    struct fastrpc_user fl = {.cctx = &c};
    struct fastrpc_pool_ctx *a, *root, *user, *pool;
    int i;

    /* Top to bottom in the Canoe v2 overlay after merge. */
    for (i = 0; i < 32; i++) add(&c, EXT_MAP_PD_TYPE, 1, false, true);
    add(&c, USER_UNSIGNEDPD_POOL, 4, false, false);
    for (i = 0; i < 3; i++) add(&c, CPZ_USERPD, 1, true, true);
    for (i = 0; i < 4; i++) add(&c, USERPD, 1, false, false);
    add(&c, ROOT_PD, 1, false, false);
    if (reverse) {
        for (i = 0; i < c.sesscount / 2; i++) {
            struct fastrpc_pool_ctx t = c.session[i];
            c.session[i] = c.session[c.sesscount - i - 1];
            c.session[c.sesscount - i - 1] = t;
        }
    }
    root = fastrpc_session_alloc(&fl, false, ROOT_PD);
    user = fastrpc_session_alloc(&fl, false, USERPD);
    pool = fastrpc_session_alloc(&fl, false, USER_UNSIGNEDPD_POOL);
    printf("order=%d root=%d user=%d unsigned=%d\n",
           reverse, !!root, !!user, !!pool);
    fflush(stdout);
    assert(root && user && pool);
    assert(root->pd_type == ROOT_PD && user->pd_type == USERPD);
    assert(pool->pd_type == USER_UNSIGNEDPD_POOL && pool->usecount == 1);
    assert(!fastrpc_session_alloc(&fl, false, ROOT_PD));
    fl.sctx = root;
    assert(fastrpc_session_alloc(&fl, false, ROOT_PD) == root);
    assert(root->usecount == 1);
    fl.sctx = NULL;
    assert(fastrpc_session_alloc(&fl, false, USER_UNSIGNEDPD_POOL) == pool);
    g_frpc.is_trusted_vm = true;
    assert(fastrpc_session_alloc(&fl, false, ROOT_PD) == pool);
    g_frpc.is_trusted_vm = false;
    assert(!fastrpc_session_alloc(&fl, false, CPZ_USERPD));
    a = fastrpc_session_alloc(&fl, true, USERPD);
    assert(a && a->secure && a->pd_type == CPZ_USERPD);
    a = fastrpc_session_alloc(&fl, false, EXT_MAP_PD_TYPE);
    assert(a && a->sharedcb && a->pd_type == EXT_MAP_PD_TYPE && !a->secure);
    fl.sharedcb = true;
    assert(!fastrpc_session_alloc(&fl, false, USERPD));
    fl.sharedcb = false;
    pool->smmucb[0].valid = false;
    assert(!fastrpc_session_alloc(&fl, false, USER_UNSIGNEDPD_POOL));
    c.dev = false;
    assert(!fastrpc_session_alloc(&fl, true, USERPD));
}
int main(void)
{
    check(1);
    check(0);
}
"""

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "sessions"
    subprocess.run([os.getenv("CC", "cc"), "-Wall", "-Werror", "-x", "c",
                    "-", "-o", exe], check=True, input=code, text=True)
    subprocess.run([exe], check=True)
print("PASS session ordering, pooling, reuse, security and invalid banks")
