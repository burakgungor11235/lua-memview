/*
** lmemview.c
** Memory viewer for Lua 5.1
*/

#include <stdio.h>
#include <string.h>

#define lmemview_c
#define LUA_LIB

#include "lua.h"

#include "lauxlib.h"
#include "lualib.h"

#include "lfunc.h"
#include "lgc.h"
#include "lmem.h"
#include "lobject.h"
#include "lstate.h"
#include "lstring.h"
#include "ltable.h"
#include "lvm.h"

#define LUA_MEMVIEWNAME "memview"

static TValue *index2adr_memview(lua_State *L, int idx) {
  if (idx > 0) {
    TValue *o = L->base + (idx - 1);
    api_check(L, idx <= L->ci->top - L->base);
    if (o >= L->top)
      return cast(TValue *, luaO_nilobject);
    else
      return o;
  } else if (idx > LUA_REGISTRYINDEX) {
    api_check(L, idx != 0 && -idx <= L->top - L->base);
    return L->top + idx;
  } else
    switch (idx) { /* pseudo-indices */
    case LUA_REGISTRYINDEX:
      return registry(L);
    case LUA_ENVIRONINDEX: {
      Closure *func = curr_func(L);
      sethvalue(L, &L->env, func->c.env);
      return &L->env;
    }
    case LUA_GLOBALSINDEX:
      return gt(L);
    default: {
      Closure *func = curr_func(L);
      idx = LUA_GLOBALSINDEX - idx;
      return (idx <= func->c.nupvalues) ? &func->c.upvalue[idx - 1]
                                        : cast(TValue *, luaO_nilobject);
    }
    }
}

static const char *typename(int tt) {
  switch (tt) {
  case LUA_TSTRING:
    return "string";
  case LUA_TUSERDATA:
    return "userdata";
  case LUA_TUPVAL:
    return "upval";
  case LUA_TFUNCTION:
    return "function";
  case LUA_TTABLE:
    return "table";
  case LUA_TTHREAD:
    return "thread";
  case LUA_TPROTO:
    return "proto";
  case LUA_TNIL:
    return "nil";
  case LUA_TBOOLEAN:
    return "boolean";
  case LUA_TNUMBER:
    return "number";
  case LUA_TLIGHTUSERDATA:
    return "lightuserdata";
  default:
    return "unknown";
  }
}

static size_t get_obj_size(GCObject *o) {
  switch (o->gch.tt) {
  case LUA_TSTRING: {
    TString *ts = gco2ts(o);
    return sizeof(TString) + (ts->tsv.len + 1) * sizeof(char);
  }
  case LUA_TUSERDATA: {
    Udata *u = gco2u(o);
    return sizeof(Udata) + u->uv.len;
  }
  case LUA_TUPVAL: {
    return sizeof(UpVal);
  }
  case LUA_TFUNCTION: {
    Closure *cl = gco2cl(o);
    return cl->c.isC ? sizeCclosure(cl->c.nupvalues)
                     : sizeLclosure(cl->l.nupvalues);
  }
  case LUA_TTABLE: {
    Table *t = gco2h(o);
    return sizeof(Table) + sizeof(TValue) * t->sizearray +
           sizeof(Node) * sizenode(t);
  }
  case LUA_TTHREAD: {
    lua_State *th = gco2th(o);
    return sizeof(lua_State) + sizeof(TValue) * th->stacksize +
           sizeof(CallInfo) * th->size_ci;
  }
  case LUA_TPROTO: {
    Proto *p = gco2p(o);
    return sizeof(Proto) + sizeof(Instruction) * p->sizecode +
           sizeof(Proto *) * p->sizep + sizeof(TValue) * p->sizek +
           sizeof(int) * p->sizelineinfo + sizeof(LocVar) * p->sizelocvars +
           sizeof(TString *) * p->sizeupvalues;
  }
  default:
    return 0;
  }
}

static void push_object_info(lua_State *L, GCObject *o, int full) {
  lua_createtable(L, 0, full ? 8 : 4);

  lua_pushstring(L, "type");
  lua_pushstring(L, typename(o->gch.tt));
  lua_settable(L, -3);

  lua_pushstring(L, "address");
  lua_pushlightuserdata(L, o);
  lua_settable(L, -3);

  lua_pushstring(L, "size");
  lua_pushinteger(L, (lua_Integer)get_obj_size(o));
  lua_settable(L, -3);

  lua_pushstring(L, "marked");
  lua_pushinteger(L, o->gch.marked);
  lua_settable(L, -3);

  if (full) {
    switch (o->gch.tt) {
    case LUA_TSTRING: {
      TString *ts = gco2ts(o);
      lua_pushstring(L, "len");
      lua_pushinteger(L, ts->tsv.len);
      lua_settable(L, -3);
      lua_pushstring(L, "value");
      lua_pushlstring(L, getstr(ts), ts->tsv.len);
      lua_settable(L, -3);
      break;
    }
    case LUA_TTABLE: {
      Table *t = gco2h(o);
      lua_pushstring(L, "sizearray");
      lua_pushinteger(L, t->sizearray);
      lua_settable(L, -3);
      lua_pushstring(L, "sizenode");
      lua_pushinteger(L, sizenode(t));
      lua_settable(L, -3);

      if (t->metatable) {
        lua_pushstring(L, "metatable");
        lua_pushlightuserdata(L, t->metatable);
        lua_settable(L, -3);
      }
      break;
    }
    case LUA_TFUNCTION: {
      Closure *cl = gco2cl(o);
      lua_pushstring(L, "isc");
      lua_pushboolean(L, cl->c.isC);
      lua_settable(L, -3);
      lua_pushstring(L, "nupvalues");
      lua_pushinteger(L, cl->c.isC ? cl->c.nupvalues : cl->l.nupvalues);
      lua_settable(L, -3);
      break;
    }
    case LUA_TPROTO: {
      Proto *p = gco2p(o);
      lua_pushstring(L, "sizecode");
      lua_pushinteger(L, p->sizecode);
      lua_settable(L, -3);
      lua_pushstring(L, "sizep");
      lua_pushinteger(L, p->sizep);
      lua_settable(L, -3);
      lua_pushstring(L, "sizek");
      lua_pushinteger(L, p->sizek);
      lua_settable(L, -3);
      lua_pushstring(L, "nups");
      lua_pushinteger(L, p->nups);
      lua_settable(L, -3);
      lua_pushstring(L, "linedefined");
      lua_pushinteger(L, p->linedefined);
      lua_settable(L, -3);
      lua_pushstring(L, "lastlinedefined");
      lua_pushinteger(L, p->lastlinedefined);
      lua_settable(L, -3);
      if (p->source) {
        lua_pushstring(L, "source");
        lua_pushstring(L, getstr(p->source));
        lua_settable(L, -3);
      }
      break;
    }
    case LUA_TTHREAD: {
      lua_State *th = gco2th(o);
      lua_pushstring(L, "stacksize");
      lua_pushinteger(L, th->stacksize);
      lua_settable(L, -3);
      lua_pushstring(L, "status");
      lua_pushinteger(L, th->status);
      lua_settable(L, -3);
      break;
    }
    case LUA_TUSERDATA: {
      Udata *u = gco2u(o);
      lua_pushstring(L, "len");
      lua_pushinteger(L, u->uv.len);
      lua_settable(L, -3);
      if (u->uv.metatable) {
        lua_pushstring(L, "metatable");
        lua_pushlightuserdata(L, u->uv.metatable);
        lua_settable(L, -3);
      }
      break;
    }
    case LUA_TUPVAL: {
      UpVal *uv = gco2uv(o);
      lua_pushstring(L, "v");
      lua_pushlightuserdata(L, uv->v);
      lua_settable(L, -3);
      break;
    }
    default:
      break;
    }
  }
}

static int memview_summary(lua_State *L) {
  global_State *g = G(L);
  int strings = 0, userdata = 0, upvals = 0, functions = 0, tables = 0,
      threads = 0, protos = 0;
  size_t total = 0;

  for (GCObject *o = g->rootgc; o != NULL; o = o->gch.next) {
    total += get_obj_size(o);
    switch (o->gch.tt) {
    case LUA_TSTRING:
      strings++;
      break;
    case LUA_TUSERDATA:
      userdata++;
      break;
    case LUA_TUPVAL:
      upvals++;
      break;
    case LUA_TFUNCTION:
      functions++;
      break;
    case LUA_TTABLE:
      tables++;
      break;
    case LUA_TTHREAD:
      threads++;
      break;
    case LUA_TPROTO:
      protos++;
      break;
    default:
      break;
    }
  }

  for (int i = 0; i < g->strt.size; i++) {
    for (GCObject *o = g->strt.hash[i]; o != NULL; o = o->gch.next) {
      if (o->gch.tt == LUA_TSTRING) {
        strings++;
        total += get_obj_size(o);
      }
    }
  }

  lua_createtable(L, 0, 9);

  lua_pushstring(L, "totalbytes");
  lua_pushinteger(L, (lua_Integer)g->totalbytes);
  lua_settable(L, -3);

  lua_pushstring(L, "calculated");
  lua_pushinteger(L, (lua_Integer)total);
  lua_settable(L, -3);

  lua_pushstring(L, "estimate");
  lua_pushinteger(L, (lua_Integer)g->estimate);
  lua_settable(L, -3);

  lua_pushstring(L, "gcthreshold");
  lua_pushinteger(L, (lua_Integer)g->GCthreshold);
  lua_settable(L, -3);

  lua_pushstring(L, "gcstate");
  lua_pushstring(L, g->gcstate == GCSpause         ? "pause"
                    : g->gcstate == GCSpropagate   ? "propagate"
                    : g->gcstate == GCSsweepstring ? "sweepstring"
                    : g->gcstate == GCSsweep       ? "sweep"
                    : g->gcstate == GCSfinalize    ? "finalize"
                                                   : "unknown");
  lua_settable(L, -3);

  lua_pushstring(L, "strings");
  lua_pushinteger(L, strings);
  lua_settable(L, -3);

  lua_pushstring(L, "userdata");
  lua_pushinteger(L, userdata);
  lua_settable(L, -3);

  lua_pushstring(L, "upvals");
  lua_pushinteger(L, upvals);
  lua_settable(L, -3);

  lua_pushstring(L, "functions");
  lua_pushinteger(L, functions);
  lua_settable(L, -3);

  lua_pushstring(L, "tables");
  lua_pushinteger(L, tables);
  lua_settable(L, -3);

  lua_pushstring(L, "threads");
  lua_pushinteger(L, threads);
  lua_settable(L, -3);

  lua_pushstring(L, "protos");
  lua_pushinteger(L, protos);
  lua_settable(L, -3);

  lua_pushstring(L, "totalobjects");
  lua_pushinteger(L, strings + userdata + upvals + functions + tables +
                         threads + protos);
  lua_settable(L, -3);

  return 1;
}

static int memview_objects(lua_State *L) {
  global_State *g = G(L);
  int n = 0;

  lua_createtable(L, 0, 0);

  for (GCObject *o = g->rootgc; o != NULL; o = o->gch.next) {
    n++;
    lua_createtable(L, 0, 4);

    lua_pushstring(L, "type");
    lua_pushstring(L, typename(o->gch.tt));
    lua_settable(L, -3);

    lua_pushstring(L, "address");
    lua_pushlightuserdata(L, o);
    lua_settable(L, -3);

    lua_pushstring(L, "size");
    lua_pushinteger(L, (lua_Integer)get_obj_size(o));
    lua_settable(L, -3);

    lua_pushstring(L, "marked");
    lua_pushinteger(L, o->gch.marked);
    lua_settable(L, -3);

    lua_rawseti(L, -2, n);
  }

  for (int i = 0; i < g->strt.size; i++) {
    for (GCObject *o = g->strt.hash[i]; o != NULL; o = o->gch.next) {
      n++;
      lua_createtable(L, 0, 4);

      lua_pushstring(L, "type");
      lua_pushstring(L, typename(o->gch.tt));
      lua_settable(L, -3);

      lua_pushstring(L, "address");
      lua_pushlightuserdata(L, o);
      lua_settable(L, -3);

      lua_pushstring(L, "size");
      lua_pushinteger(L, (lua_Integer)get_obj_size(o));
      lua_settable(L, -3);

      lua_pushstring(L, "marked");
      lua_pushinteger(L, o->gch.marked);
      lua_settable(L, -3);

      lua_rawseti(L, -2, n);
    }
  }

  return 1;
}

static int memview_full(lua_State *L) {
  global_State *g = G(L);
  int n = 0;

  lua_createtable(L, 0, 0);

  for (GCObject *o = g->rootgc; o != NULL; o = o->gch.next) {
    n++;
    push_object_info(L, o, 1);
    lua_rawseti(L, -2, n);
  }

  for (int i = 0; i < g->strt.size; i++) {
    for (GCObject *o = g->strt.hash[i]; o != NULL; o = o->gch.next) {
      n++;
      push_object_info(L, o, 1);
      lua_rawseti(L, -2, n);
    }
  }

  return 1;
}

static int memview_sizeof(lua_State *L) {
  TValue *obj__ = index2adr_memview(L, 1);
  if (obj__ == NULL || ttype(obj__) == LUA_TNONE || ttype(obj__) == LUA_TNIL) {
    lua_pushinteger(L, 0);
    return 1;
  }
  if (ttisnumber(obj__)) {
    lua_pushinteger(L, sizeof(lua_Number));
    return 1;
  }
  if (ttisboolean(obj__)) {
    lua_pushinteger(L, sizeof(int));
    return 1;
  }
  if (ttisstring(obj__)) {
    TString *ts = rawtsvalue(obj__);
    lua_pushinteger(L, sizeof(TString) + (ts->tsv.len + 1) * sizeof(char));
    return 1;
  }
  if (ttisuserdata(obj__)) {
    Udata *u = uvalue(obj__);
    lua_pushinteger(L, sizeof(Udata) + u->uv.len);
    return 1;
  }
  if (ttistable(obj__)) {
    Table *t = hvalue(obj__);
    lua_pushinteger(L, sizeof(Table) + sizeof(TValue) * t->sizearray +
                           sizeof(Node) * sizenode(t));
    return 1;
  }
  if (ttisfunction(obj__)) {
    Closure *cl = clvalue(obj__);
    lua_pushinteger(L, cl->c.isC ? sizeCclosure(cl->c.nupvalues)
                                 : sizeLclosure(cl->l.nupvalues));
    return 1;
  }
  if (ttisthread(obj__)) {
    lua_State *th = thvalue(obj__);
    lua_pushinteger(L, sizeof(lua_State) + sizeof(TValue) * th->stacksize +
                           sizeof(CallInfo) * th->size_ci);
    return 1;
  }
  lua_pushinteger(L, 0);
  return 1;
}

static const luaL_Reg memview_funcs[] = {{"summary", memview_summary},
                                         {"objects", memview_objects},
                                         {"full", memview_full},
                                         {"sizeof", memview_sizeof},
                                         {NULL, NULL}};

LUALIB_API int luaopen_memview(lua_State *L) {
  luaL_register(L, LUA_MEMVIEWNAME, memview_funcs);
  return 1;
}
