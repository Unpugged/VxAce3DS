/*
 * Ruby Marshal format 4.8, as written by RGSS3 (MRI 1.9.2): all of VX Ace's data files, the
 * scripts archive and save files use it. Load and dump follow MRI's object numbering, so
 * saves are interchangeable with the PC version.
 */
#ifdef HAVE_MRUBY

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <3ds.h>
#include <mruby.h>
#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/data.h>
#include <mruby/error.h>
#include <mruby/hash.h>
#include <mruby/numeric.h>
#include <mruby/proc.h>
#include <mruby/range.h>
#include <mruby/string.h>
#include <mruby/variable.h>

#include "heap.h"
#include "log.h"
#include "prof.h"
#include "rgss/binding.h"

#define MARSHAL_MAJOR 4
#define MARSHAL_MINOR 8

/* Growable C arrays owned by a GC-managed object, so an exception mid-way doesn't leak them. */
typedef struct
{
	void* items;
	size_t count, cap;
} Scratch;

static void scratch_free(mrb_state* mrb, void* p)
{
	Scratch* s = p;
	if (s) free(s->items);
	free(s);
}

static const mrb_data_type scratch_type = { "MarshalScratch", scratch_free };

static Scratch* scratch_new(mrb_state* mrb, mrb_value* holder)
{
	Scratch* s = mrb_calloc(mrb, 1, sizeof(Scratch));   /* evicts bitmaps / raises instead of NULL */
	*holder = mrb_obj_value(mrb_data_object_alloc(mrb, mrb->object_class, s, &scratch_type));
	return s;
}

static void* scratch_grow(mrb_state* mrb, Scratch* s, size_t item_size)
{
	if (s->count == s->cap)
	{
		size_t cap = s->cap ? s->cap * 2 : 64;
		s->items = mrb_realloc(mrb, s->items, cap * item_size);   /* raises (keeping the old block) on failure */
		s->cap = cap;
	}
	return (char*)s->items + s->count++ * item_size;
}

/* "RPG::Actor" -> the class. */
static mrb_value path_to_class(mrb_state* mrb, const char* path, size_t len)
{
	mrb_value mod = mrb_obj_value(mrb->object_class);
	size_t start = 0;
	for (size_t i = 0; i <= len; i++)
	{
		if (i < len && !(path[i] == ':' && i + 1 < len && path[i + 1] == ':')) continue;
		mrb_sym name = mrb_intern(mrb, path + start, i - start);
		if (!mrb_const_defined(mrb, mod, name))
			mrb_raisef(mrb, E_ARGUMENT_ERROR, "undefined class/module %s", mrb_str_to_cstr(mrb, mrb_str_new(mrb, path, len)));
		mod = mrb_const_get(mrb, mod, name);
		start = i + 2;
		i++;
	}
	if (!mrb_class_p(mod) && !mrb_module_p(mod))
		mrb_raisef(mrb, E_TYPE_ERROR, "%s does not refer to class/module", mrb_str_to_cstr(mrb, mrb_str_new(mrb, path, len)));
	return mod;
}

/* ================================================================ load */

typedef struct
{
	mrb_state* mrb;
	const uint8_t *start, *p, *end;
	mrb_value objects;   /* Array: every non-immediate object, in order of appearance */
	Scratch* syms;       /* mrb_sym[] */
	Scratch* classes;    /* ClassEntry[]: classes already looked up in this load */

	/* Lazy lists (see "lazy lists" below). Zero in an ordinary load. */
	struct LazyFile* lazy_file;   /* set: RPG::CommonEvent's @list is skipped and read when used */
	struct RClass* lazy_class;
	mrb_sym lazy_ivar;
	Scratch* skips;      /* SkipRange[]: the objects that were skipped, by number */
	mrb_int skipped;     /* objects skipped so far */
	mrb_int range_base;  /* number of the first object of the list being skipped */
	bool bad_link;       /* the list being skipped refers to an object before it */
	mrb_int obj_base;    /* reading one list: the number its first object had in the file */
} Loader;

typedef struct
{
	mrb_int start, count;
} SkipRange;

/* A class named in the data, looked up once per load. Data files name few classes (RPG::Event,
 * RPG::EventCommand, ...) many thousands of times, and resolving "A::B" walks constants each time. */
typedef struct
{
	mrb_sym name;
	struct RClass* cls;
	bool plain_alloc;    /* allocate is the built-in one and makes a plain object: skip the call */
} ClassEntry;

static bool ran_short;   /* the last error was running out of data (see load_io) */

static void short_data(Loader* L)
{
	mrb_state* mrb = L->mrb;
	ran_short = true;
	mrb_raise(mrb, E_ARGUMENT_ERROR, "marshal data too short");
}

static int r_byte(Loader* L)
{
	if (L->p >= L->end) short_data(L);
	return *L->p++;
}

static int64_t r_long(Loader* L)
{
	int c = (signed char)r_byte(L);
	if (c == 0) return 0;
	if (c > 0)
	{
		if (c > 4) return c - 5;
		int64_t x = 0;
		for (int i = 0; i < c; i++) x |= (int64_t)r_byte(L) << (8 * i);
		return x;
	}
	if (c < -4) return c + 5;
	int64_t x = -1;
	for (int i = 0; i < -c; i++)
	{
		x &= ~((int64_t)0xff << (8 * i));
		x |= (int64_t)r_byte(L) << (8 * i);
	}
	return x;
}

static const uint8_t* r_bytes(Loader* L, size_t* len)
{
	int64_t n = r_long(L);
	if (n < 0 || n > L->end - L->p) short_data(L);
	const uint8_t* b = L->p;
	L->p += n;
	*len = (size_t)n;
	return b;
}

static mrb_value r_entry(Loader* L, mrb_value v)
{
	mrb_ary_push(L->mrb, L->objects, v);
	return v;
}

/* Reserves the next object number for something built after its contents are read. */
static mrb_int r_reserve(Loader* L)
{
	mrb_ary_push(L->mrb, L->objects, mrb_nil_value());
	return RARRAY_LEN(L->objects) - 1;
}

static mrb_value r_object(Loader* L);

static mrb_sym r_symreal(Loader* L)
{
	size_t len;
	const uint8_t* b = r_bytes(L, &len);
	mrb_sym s = mrb_intern(L->mrb, (const char*)b, len);
	*(mrb_sym*)scratch_grow(L->mrb, L->syms, sizeof(mrb_sym)) = s;
	return s;
}

static mrb_sym r_symbol(Loader* L)
{
	mrb_state* mrb = L->mrb;
	int type = r_byte(L);
	switch (type)
	{
	case ':': return r_symreal(L);
	case ';':
	{
		int64_t i = r_long(L);
		if (i < 0 || (size_t)i >= L->syms->count) mrb_raise(L->mrb, E_ARGUMENT_ERROR, "bad symbol link");
		return ((mrb_sym*)L->syms->items)[i];
	}
	case 'I':   /* symbol with an encoding */
	{
		if (r_byte(L) != ':') mrb_raise(L->mrb, E_ARGUMENT_ERROR, "dump format error (symlink with encoding)");
		mrb_sym s = r_symreal(L);
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) { r_symbol(L); r_object(L); }
		return s;
	}
	default:
		mrb_raisef(L->mrb, E_ARGUMENT_ERROR, "dump format error for symbol(0x%x)", type);
	}
	return 0;
}

/* True when cls.allocate would be Class#allocate (not overridden) and would return a plain object. */
static bool plain_alloc(mrb_state* mrb, struct RClass* c)
{
	if (c->tt != MRB_TT_CLASS || MRB_UNDEF_ALLOCATOR_P(c)) return false;
	enum mrb_vtype tt = MRB_INSTANCE_TT(c);
	if (tt != 0 && tt != MRB_TT_OBJECT) return false;
	if (c == mrb->nil_class || c == mrb->false_class) return false;
	struct RClass* base = mrb->class_class;
	mrb_method_t builtin = mrb_method_search_vm(mrb, &base, mrb_intern_lit(mrb, "allocate"));
	struct RClass* meta = mrb_class(mrb, mrb_obj_value(c));
	mrb_method_t m = mrb_method_search_vm(mrb, &meta, mrb_intern_lit(mrb, "allocate"));
	if (MRB_METHOD_UNDEF_P(m) || MRB_METHOD_UNDEF_P(builtin)) return false;
	if (!MRB_METHOD_CFUNC_P(m) || !MRB_METHOD_CFUNC_P(builtin)) return false;
	return MRB_METHOD_CFUNC(m) == MRB_METHOD_CFUNC(builtin);
}

static ClassEntry* r_class_entry(Loader* L)
{
	mrb_sym name = r_symbol(L);
	ClassEntry* e = L->classes->items;
	for (size_t i = 0; i < L->classes->count; i++)
		if (e[i].name == name) return &e[i];
	mrb_int len;
	const char* s = mrb_sym_name_len(L->mrb, name, &len);
	mrb_value cls = path_to_class(L->mrb, s, (size_t)len);
	ClassEntry* n = scratch_grow(L->mrb, L->classes, sizeof(ClassEntry));
	n->name = name;
	n->cls = mrb_class_ptr(cls);
	n->plain_alloc = plain_alloc(L->mrb, n->cls);
	return n;
}

static mrb_value r_class(Loader* L) { return mrb_obj_value(r_class_entry(L)->cls); }

/* ================================================================ lazy lists
 *
 * Some games keep megabytes of event commands in CommonEvents.rvdata2 (Princess & Conquest: 18 MB,
 * 523,000 commands, several times the 3DS's memory once loaded). When a data file is that big,
 * load_data skips each RPG::CommonEvent's @list: it only notes where the list is in the file, and
 * RPG::CommonEvent#list (ruby/20_rpg.rb) reads it from there the first time it's needed.
 *
 * Objects are numbered in the order they appear, and later data refers back to them by number, so a
 * skipped list still counts its objects (SkipRange). A list that refers to an object before it is
 * read normally instead. Reading one list later starts with the symbols the file had defined up to
 * it, and object numbers offset by obj_base. */

typedef struct LazyFile
{
	char path[256];
	mrb_sym* syms;       /* every symbol the file defines, in order */
	size_t nsyms;
} LazyFile;

typedef struct
{
	LazyFile* file;
	uint32_t offset, size;   /* bytes of the list in the file */
	mrb_int obj_base;
	uint32_t nsyms;          /* symbols defined before the list */
} LazyList;

static LazyList* lazy_lists;
static size_t lazy_count, lazy_cap;

/* An object number from a link, as an index into L->objects. -1: a skipped object. */
static int64_t r_link(Loader* L, int64_t i)
{
	i -= L->obj_base;
	if (!L->skips || L->skips->count == 0) return i;
	const SkipRange* s = L->skips->items;
	int64_t adjust = 0;
	for (size_t k = 0; k < L->skips->count && s[k].start <= i; k++)
	{
		if (i < s[k].start + s[k].count) return -1;
		adjust += s[k].count;
	}
	return i - adjust;
}

static void skip_object(Loader* L);

static void skip_symbol(Loader* L)
{
	mrb_state* mrb = L->mrb;
	int type = r_byte(L);
	if (type == ':') { r_symreal(L); return; }
	if (type == ';') { r_long(L); return; }
	if (type == 'I')
	{
		if (r_byte(L) != ':') mrb_raise(L->mrb, E_ARGUMENT_ERROR, "dump format error (symlink with encoding)");
		r_symreal(L);
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) { skip_symbol(L); skip_object(L); }
		return;
	}
	mrb_raisef(L->mrb, E_ARGUMENT_ERROR, "dump format error for symbol(0x%x)", type);
}

/* Walks over one object without building it, counting the objects and defining the symbols in it. */
static void skip_object(Loader* L)
{
	mrb_state* mrb = L->mrb;
	size_t len;
	int type = r_byte(L);
	switch (type)
	{
	case '0': case 'T': case 'F': break;
	case 'i': r_long(L); break;
	case ':': r_symreal(L); break;
	case ';': r_long(L); break;
	case '@':
	{
		int64_t i = r_long(L);
		if (i < L->range_base) L->bad_link = true;
		break;
	}
	case 'I':
	{
		skip_object(L);
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) { skip_symbol(L); skip_object(L); }
		break;
	}
	case 'f': case '"': L->skipped++; r_bytes(L, &len); break;
	case '/': L->skipped++; r_bytes(L, &len); r_byte(L); break;
	case 'l':
	{
		L->skipped++;
		r_byte(L);
		int64_t n = r_long(L);
		if (n < 0 || n * 2 > L->end - L->p) short_data(L);
		L->p += n * 2;
		break;
	}
	case '[':
	{
		L->skipped++;
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) skip_object(L);
		break;
	}
	case '{': case '}':
	{
		L->skipped++;
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) { skip_object(L); skip_object(L); }
		if (type == '}') skip_object(L);
		break;
	}
	case 'o':
	{
		skip_symbol(L);
		L->skipped++;
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) { skip_symbol(L); skip_object(L); }
		break;
	}
	case 'u': skip_symbol(L); r_bytes(L, &len); L->skipped++; break;
	case 'U': skip_symbol(L); L->skipped++; skip_object(L); break;
	case 'e': case 'C': skip_symbol(L); skip_object(L); break;
	case 'S':
	{
		skip_symbol(L);
		L->skipped++;
		int64_t n = r_long(L);
		for (int64_t i = 0; i < n; i++) { skip_symbol(L); skip_object(L); }
		break;
	}
	case 'c': case 'm': case 'M': r_bytes(L, &len); L->skipped++; break;
	default:
		mrb_raisef(L->mrb, E_ARGUMENT_ERROR, "dump format error (0x%x)", type);
	}
}

/* @list of an RPG::CommonEvent in a lazy load: skipped and noted, or read if it can't be. */
static mrb_value r_lazy(Loader* L, mrb_value obj)
{
	mrb_state* mrb = L->mrb;
	const uint8_t* at = L->p;
	size_t nsyms = L->syms->count;
	mrb_int before = L->skipped;
	L->range_base = RARRAY_LEN(L->objects) + L->skipped;
	L->bad_link = false;
	skip_object(L);
	mrb_int count = L->skipped - before;
	if (L->bad_link || count == 0 || L->p - at > 0x7fffffff)
	{
		L->p = at;   /* read it now, as usual */
		L->syms->count = nsyms;
		L->skipped = before;
		return r_object(L);
	}
	SkipRange* s = scratch_grow(mrb, L->skips, sizeof(SkipRange));
	s->start = L->range_base;
	s->count = count;
	if (lazy_count == lazy_cap)
	{
		size_t cap = lazy_cap ? lazy_cap * 2 : 256;
		LazyList* n = realloc(lazy_lists, cap * sizeof(LazyList));
		if (!n) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory: lazy list table");
		lazy_lists = n;
		lazy_cap = cap;
	}
	LazyList* e = &lazy_lists[lazy_count];
	e->file = L->lazy_file;
	e->offset = (uint32_t)(at - L->start);
	e->size = (uint32_t)(L->p - at);
	e->obj_base = L->range_base;
	e->nsyms = (uint32_t)nsyms;
	mrb_iv_set(mrb, obj, mrb_intern_lit(mrb, "@lazy_list"), mrb_int_value(mrb, (mrb_int)lazy_count));
	lazy_count++;
	return mrb_nil_value();
}

/* Instance variables after an object ('o') or an 'I' wrapper. Encoding markers are skipped. */
static void r_ivars(Loader* L, mrb_value obj)
{
	int64_t n = r_long(L);
	int arena = mrb_gc_arena_save(L->mrb);
	for (int64_t i = 0; i < n; i++)
	{
		mrb_sym key = r_symbol(L);
		mrb_value val = (L->lazy_file && key == L->lazy_ivar && !mrb_immediate_p(obj) && mrb_obj_class(L->mrb, obj) == L->lazy_class)
			? r_lazy(L, obj) : r_object(L);
		mrb_int len;
		const char* name = mrb_sym_name_len(L->mrb, key, &len);
		if (len > 1 && name[0] == '@' && !mrb_immediate_p(obj)) mrb_iv_set(L->mrb, obj, key, val);
		mrb_gc_arena_restore(L->mrb, arena);   /* obj is kept by L->objects (or the caller) */
	}
}

static mrb_value r_float(Loader* L)
{
	size_t len;
	const uint8_t* b = r_bytes(L, &len);
	char buf[64];
	if (len >= sizeof(buf)) len = sizeof(buf) - 1;
	memcpy(buf, b, len);
	buf[len] = 0;
	double d;
	if (strcmp(buf, "nan") == 0) d = NAN;
	else if (strcmp(buf, "inf") == 0) d = INFINITY;
	else if (strcmp(buf, "-inf") == 0) d = -INFINITY;
	else d = strtod(buf, NULL);
	return mrb_float_value(L->mrb, d);
}

static mrb_value r_bignum(Loader* L)
{
	mrb_state* mrb = L->mrb;
	int sign = r_byte(L);
	int64_t words = r_long(L);
	if (words < 0 || words * 2 > L->end - L->p) short_data(L);
	size_t n = (size_t)words * 2;
	const uint8_t* b = L->p;
	L->p += n;
	/* Little-endian bytes -> hex text -> Integer (mruby-bigint takes it from there). */
	mrb_value hex = mrb_str_new_capa(mrb, n * 2 + 2);
	static const char digits[] = "0123456789abcdef";
	if (sign == '-') mrb_str_cat_lit(mrb, hex, "-");
	for (size_t i = n; i-- > 0;)
	{
		char pair[2] = { digits[b[i] >> 4], digits[b[i] & 15] };
		mrb_str_cat(mrb, hex, pair, 2);
	}
	if (n == 0) mrb_str_cat_lit(mrb, hex, "0");
	return mrb_str_to_inum(mrb, hex, 16, FALSE);
}

static mrb_value r_object(Loader* L)
{
	mrb_state* mrb = L->mrb;
	int arena = mrb_gc_arena_save(mrb);
	mrb_value v;
	int type = r_byte(L);

	switch (type)
	{
	case '0': v = mrb_nil_value(); break;
	case 'T': v = mrb_true_value(); break;
	case 'F': v = mrb_false_value(); break;
	case 'i': v = mrb_int_value(mrb, (mrb_int)r_long(L)); break;
	case ':': v = mrb_symbol_value(r_symreal(L)); break;
	case ';': L->p--; v = mrb_symbol_value(r_symbol(L)); break;

	case '@':
	{
		int64_t i = r_link(L, r_long(L));
		if (i < 0 || i >= RARRAY_LEN(L->objects)) mrb_raise(mrb, E_ARGUMENT_ERROR, "dump format error (unlinked)");
		v = RARRAY_PTR(L->objects)[i];
		break;
	}

	case 'I':
		v = r_object(L);
		r_ivars(L, v);
		break;

	case 'f': v = r_entry(L, r_float(L)); break;
	case 'l': v = r_entry(L, r_bignum(L)); break;

	case '"':
	{
		size_t len;
		const uint8_t* b = r_bytes(L, &len);
		v = r_entry(L, mrb_str_new(mrb, (const char*)b, len));
		break;
	}

	case '/':
	{
		size_t len;
		const uint8_t* b = r_bytes(L, &len);
		mrb_value src = mrb_str_new(mrb, (const char*)b, len);
		int opts = r_byte(L);
		mrb_value re = mrb_obj_value(mrb_class_get(mrb, "Regexp"));
		v = r_entry(L, mrb_funcall(mrb, re, "new", 2, src, mrb_fixnum_value(opts & 7)));
		break;
	}

	case '[':
	{
		int64_t n = r_long(L);
		v = r_entry(L, mrb_ary_new_capa(mrb, (mrb_int)(n < 4096 ? n : 4096)));
		int a = mrb_gc_arena_save(mrb);
		for (int64_t i = 0; i < n; i++)
		{
			mrb_ary_push(mrb, v, r_object(L));
			mrb_gc_arena_restore(mrb, a);
		}
		break;
	}

	case '{':
	case '}':
	{
		int64_t n = r_long(L);
		v = r_entry(L, mrb_hash_new(mrb));
		int a = mrb_gc_arena_save(mrb);
		for (int64_t i = 0; i < n; i++)
		{
			mrb_value key = r_object(L);
			mrb_value val = r_object(L);
			mrb_hash_set(mrb, v, key, val);
			mrb_gc_arena_restore(mrb, a);
		}
		if (type == '}') mrb_funcall(mrb, v, "default=", 1, r_object(L));
		break;
	}

	case 'o':
	{
		ClassEntry* ce = r_class_entry(L);
		mrb_value cls = mrb_obj_value(ce->cls);
		if (ce->cls == mrb->range_class)
		{
			/* Range is dumped as an object with excl/begin/end. */
			mrb_int slot = r_reserve(L);
			mrb_value beg = mrb_nil_value(), fin = mrb_nil_value();
			bool excl = false;
			int64_t n = r_long(L);
			for (int64_t i = 0; i < n; i++)
			{
				const char* key = mrb_sym_name(mrb, r_symbol(L));
				mrb_value val = r_object(L);
				if (strcmp(key, "excl") == 0) excl = mrb_test(val);
				else if (strcmp(key, "begin") == 0) beg = val;
				else if (strcmp(key, "end") == 0) fin = val;
			}
			v = mrb_range_new(mrb, beg, fin, excl);
			mrb_ary_set(mrb, L->objects, slot, v);
			break;
		}
		if (ce->plain_alloc) v = r_entry(L, mrb_obj_value(mrb_obj_alloc(mrb, MRB_TT_OBJECT, ce->cls)));
		else v = r_entry(L, mrb_funcall(mrb, cls, "allocate", 0));
		r_ivars(L, v);
		break;
	}

	case 'u':   /* class with _load */
	{
		mrb_value cls = r_class(L);
		size_t len;
		const uint8_t* b = r_bytes(L, &len);
		mrb_value data = mrb_str_new(mrb, (const char*)b, len);
		if (!mrb_respond_to(mrb, cls, mrb_intern_lit(mrb, "_load")))
			mrb_raisef(mrb, E_TYPE_ERROR, "class %v needs to have method `_load'", cls);
		v = r_entry(L, mrb_funcall(mrb, cls, "_load", 1, data));
		break;
	}

	case 'U':   /* class with marshal_load */
	{
		mrb_value cls = r_class(L);
		v = r_entry(L, mrb_funcall(mrb, cls, "allocate", 0));
		mrb_value data = r_object(L);
		mrb_funcall(mrb, v, "marshal_load", 1, data);
		break;
	}

	case 'e':   /* extended by a module */
	{
		mrb_value mod = r_class(L);
		v = r_object(L);
		mrb_funcall(mrb, v, "extend", 1, mod);
		break;
	}

	case 'C':   /* subclass of String/Array/Hash/Regexp */
	{
		mrb_value cls = r_class(L);
		v = r_object(L);
		if (!mrb_immediate_p(v)) mrb_basic_ptr(v)->c = mrb_class_ptr(cls);
		break;
	}

	case 'S':
	{
		mrb_value cls = r_class(L);
		mrb_int slot = r_reserve(L);
		int64_t n = r_long(L);
		mrb_value vals = mrb_ary_new(mrb);
		for (int64_t i = 0; i < n; i++)
		{
			r_symbol(L);
			mrb_ary_push(mrb, vals, r_object(L));
		}
		v = mrb_funcall_argv(mrb, cls, mrb_intern_lit(mrb, "new"), RARRAY_LEN(vals), RARRAY_PTR(vals));
		mrb_ary_set(mrb, L->objects, slot, v);
		break;
	}

	case 'c':
	case 'm':
	case 'M':
	{
		size_t len;
		const uint8_t* b = r_bytes(L, &len);
		v = r_entry(L, path_to_class(mrb, (const char*)b, len));
		break;
	}

	default:
		mrb_raisef(mrb, E_ARGUMENT_ERROR, "dump format error (0x%x)", type);
	}

	mrb_gc_arena_restore(mrb, arena);
	mrb_gc_protect(mrb, v);
	return v;
}

static mrb_value load_body(mrb_state* mrb, void* ud) { return r_object((Loader*)ud); }

/* Parses one object from data; *used gets the number of bytes consumed. With lazy, RPG::CommonEvent
 * lists are skipped (lazy lists, above); with list, data is one list noted by a lazy load. */
static mrb_value marshal_load_with(mrb_state* mrb, const uint8_t* data, size_t size, size_t* used,
                                   LazyFile* lazy, const LazyList* list)
{
	Loader L = { mrb, data, data, data + size, mrb_nil_value(), NULL, NULL };
	if (!list)
	{
		if (size < 2) mrb_raise(mrb, E_ARGUMENT_ERROR, "marshal data too short");
		if (data[0] != MARSHAL_MAJOR || data[1] > MARSHAL_MINOR)
			mrb_raisef(mrb, E_TYPE_ERROR, "incompatible marshal file format (can't be read)\n\tformat version %d.%d required; %d.%d given",
			           MARSHAL_MAJOR, MARSHAL_MINOR, data[0], data[1]);
		L.p += 2;
	}

	int arena = mrb_gc_arena_save(mrb);
	mrb_value holder, holder2, holder3;
	L.syms = scratch_new(mrb, &holder);
	L.classes = scratch_new(mrb, &holder2);
	L.objects = mrb_ary_new(mrb);
	if (lazy)
	{
		L.lazy_file = lazy;
		L.skips = scratch_new(mrb, &holder3);
		L.lazy_ivar = mrb_intern_lit(mrb, "@list");
		mrb_value rpg = mrb_obj_value(mrb_module_get(mrb, "RPG"));
		L.lazy_class = mrb_class_ptr(mrb_const_get(mrb, rpg, mrb_intern_lit(mrb, "CommonEvent")));
	}
	if (list)
	{
		for (uint32_t i = 0; i < list->nsyms; i++)
			*(mrb_sym*)scratch_grow(mrb, L.syms, sizeof(mrb_sym)) = list->file->syms[i];
		L.obj_base = list->obj_base;
	}

	/* Nearly everything built while loading stays alive, so collecting during the load only
	 * rescans an ever-larger heap: a 800 KB map took ~50 s on a New 3DS, mostly in GC. Turn it
	 * off for the load (put back even if the data is bad) and let the next cycle catch up. */
	mrb_bool was_disabled = mrb->gc.disabled;
	if (size > 64 * 1024 && rgss_can_collect() && heap_would_grow(size * 10)) mrb_full_gc(mrb);   /* objects take about that */
	mrb->gc.disabled = TRUE;
	size_t lazy_start = lazy_count;
	mrb_bool failed;
	mrb_value v = mrb_protect_error(mrb, load_body, &L, &failed);
	mrb->gc.disabled = was_disabled;
	if (failed) { lazy_count = lazy_start; mrb_exc_raise(mrb, v); }
	if (lazy)
	{
		lazy->nsyms = L.syms->count;
		lazy->syms = malloc(lazy->nsyms * sizeof(mrb_sym) + 1);
		if (!lazy->syms) { lazy_count = lazy_start; mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory: lazy list symbols"); }
		memcpy(lazy->syms, L.syms->items, lazy->nsyms * sizeof(mrb_sym));
	}

	*used = (size_t)(L.p - L.start);
	mrb_gc_arena_restore(mrb, arena);
	mrb_gc_protect(mrb, v);
	return v;
}

static mrb_value marshal_load_bytes(mrb_state* mrb, const uint8_t* data, size_t size, size_t* used)
{
	return marshal_load_with(mrb, data, size, used, NULL, NULL);
}

mrb_value rgss_marshal_load(mrb_state* mrb, mrb_value str)
{
	size_t used;
	mrb_value keep = mrb_str_dup(mrb, str);   /* the game could change str from a _load method */
	return marshal_load_bytes(mrb, (const uint8_t*)RSTRING_PTR(keep), RSTRING_LEN(keep), &used);
}

typedef struct
{
	const uint8_t* buf;
	size_t n, used;
	LazyFile* lf;
	const LazyList* e;
} LazyArgs;

static mrb_value lazy_body(mrb_state* mrb, void* ud)
{
	LazyArgs* a = ud;
	return marshal_load_with(mrb, a->buf, a->n, &a->used, a->lf, NULL);
}

static mrb_value list_body(mrb_state* mrb, void* ud)
{
	LazyArgs* a = ud;
	return marshal_load_with(mrb, a->buf, a->n, &a->used, NULL, a->e);
}

/* A buffer for a big read: from the graphics (linear) heap when it has room, which is mostly empty
 * while a game loads its database, so the main heap doesn't grow for good (heap.h). */
static void* big_alloc(size_t n, bool* linear)
{
	void* p = linearAlloc(n);
	*linear = p != NULL;
	return p ? p : malloc(n);
}

static void big_free(void* p, bool linear)
{
	if (linear) linearFree(p); else free(p);
}

static bool read_range(FILE* f, long offset, uint8_t* buf, size_t size)
{
	if (fseek(f, offset, SEEK_SET) != 0) return false;
	size_t got = 0;
	while (got < size)
	{
		size_t want = size - got > 1024 * 1024 ? 1024 * 1024 : size - got;
		size_t n = fread(buf + got, 1, want, f);
		if (n == 0) return false;
		got += n;
	}
	return true;
}

/* load_data for a big file (io.c): like Marshal.load of its contents, but RPG::CommonEvent lists
 * stay in the file until used. Nil if the file can't be read; raises if the data can't be loaded
 * this way, and the caller then loads it as usual. */
mrb_value rgss_marshal_load_lazy(mrb_state* mrb, const char* path)
{
	FILE* f = fopen(path, "rb");
	if (!f) return mrb_nil_value();
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	bool linear;
	uint8_t* buf = n > 0 ? big_alloc((size_t)n, &linear) : NULL;
	if (!buf || !read_range(f, 0, buf, (size_t)n))
	{
		fclose(f);
		if (buf) big_free(buf, linear);
		return mrb_nil_value();
	}
	fclose(f);
	LazyFile* lf = calloc(1, sizeof(LazyFile));
	if (!lf) { big_free(buf, linear); mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory: lazy file"); }
	snprintf(lf->path, sizeof(lf->path), "%s", path);
	mrb_bool failed;
	LazyArgs a = { buf, (size_t)n, 0, lf, NULL };
	mrb_value v = mrb_protect_error(mrb, lazy_body, &a, &failed);
	big_free(buf, linear);
	if (failed) { free(lf); mrb_exc_raise(mrb, v); }
	return v;
}

/* Marshal.__lazy_list(handle): reads a list a lazy load left in its file. */
static mrb_value m_lazy_list(mrb_state* mrb, mrb_value self)
{
	mrb_int h;
	mrb_get_args(mrb, "i", &h);
	if (h < 0 || (size_t)h >= lazy_count) mrb_raise(mrb, E_INDEX_ERROR, "no such lazy list");
	const LazyList* e = &lazy_lists[h];
	FILE* f = fopen(e->file->path, "rb");
	if (!f) mrb_raisef(mrb, E_RUNTIME_ERROR, "can't open %s", e->file->path);
	bool linear;
	uint8_t* buf = big_alloc(e->size, &linear);
	bool ok = buf && read_range(f, (long)e->offset, buf, e->size);
	fclose(f);
	if (!ok) { if (buf) big_free(buf, linear); mrb_raisef(mrb, E_RUNTIME_ERROR, "can't read %s", e->file->path); }
	uint64_t pt = prof_enter();
	mrb_bool failed;
	LazyArgs a = { buf, e->size, 0, NULL, e };
	mrb_value v = mrb_protect_error(mrb, list_body, &a, &failed);
	prof_leave(PROF_UNMARSHAL, pt, NULL);
	big_free(buf, linear);
	if (failed) mrb_exc_raise(mrb, v);
	return v;
}

/* Marshal.__lazy_size(handle): bytes the list takes in its file, for the cache in ruby/20_rpg.rb. */
static mrb_value m_lazy_size(mrb_state* mrb, mrb_value self)
{
	mrb_int h;
	mrb_get_args(mrb, "i", &h);
	if (h < 0 || (size_t)h >= lazy_count) return mrb_fixnum_value(0);
	return mrb_int_value(mrb, (mrb_int)lazy_lists[h].size);
}

/* Marshal.load(string_or_io, proc = nil). From an IO, the rest of the stream is read and the
 * position is put back right after the object, so several objects can be read in a row
 * (VX Ace save files hold a header and then the contents). */
typedef struct
{
	const uint8_t* buf;
	size_t n, used;
} ScanArgs;

/* Finds where the object starting at buf ends, without building it (skip_object). */
static mrb_value scan_body(mrb_state* mrb, void* ud)
{
	ScanArgs* a = ud;
	Loader L = { mrb, a->buf, a->buf, a->buf + a->n, mrb_nil_value(), NULL, NULL };
	mrb_value holder;
	L.syms = scratch_new(mrb, &holder);
	if (a->n < 2) short_data(&L);
	L.p += 2;
	skip_object(&L);
	a->used = (size_t)(L.p - L.start);
	return mrb_nil_value();
}

/* Marshal.load(file): reads only the object at the file's position, then leaves the file just after
 * it. Save screens load the small header at the start of each save, several times per screen;
 * reading the whole save each time (PnC: 6-7 MB) froze the load screen on a 3DS. The file is read
 * in pieces growing 4 times, each scanned for the object's end without building anything, and the
 * object is then built once. A save screen reads the same headers again and again, so the size each
 * took last time (by path and position) is what the next read asks for first. */
static struct { char path[96]; mrb_int pos; size_t used; } io_hint[8];
static int io_hint_next;

static mrb_value load_io(mrb_state* mrb, mrb_value src, mrb_int pos)
{
	u64 t0 = osGetTime();
	mrb_value path = mrb_respond_to(mrb, src, mrb_intern_lit(mrb, "path")) ? mrb_funcall(mrb, src, "path", 0) : mrb_nil_value();
	const char* p = mrb_string_p(path) && RSTRING_LEN(path) < 96 ? mrb_str_to_cstr(mrb, path) : NULL;
	int hint = -1;
	for (int i = 0; p && i < 8; i++)
		if (io_hint[i].used && io_hint[i].pos == pos && strcmp(io_hint[i].path, p) == 0) hint = i;
	mrb_int want = hint >= 0 ? (mrb_int)io_hint[hint].used : 64 * 1024;
	mrb_value buf = mrb_str_new_capa(mrb, want);
	int ai = mrb_gc_arena_save(mrb);

	size_t used = 0;
	for (;;)
	{
		mrb_int ask = want - RSTRING_LEN(buf);
		mrb_value more = mrb_funcall(mrb, src, "read", 1, mrb_int_value(mrb, ask));
		bool eof = !mrb_string_p(more) || RSTRING_LEN(more) < ask;
		if (mrb_string_p(more)) mrb_str_cat_str(mrb, buf, more);
		mrb_gc_arena_restore(mrb, ai);
		if (RSTRING_LEN(buf) == 0) mrb_raise(mrb, mrb_class_get(mrb, "EOFError"), "end of file reached");

		ScanArgs a = { (const uint8_t*)RSTRING_PTR(buf), (size_t)RSTRING_LEN(buf), 0 };
		mrb_bool failed;
		ran_short = false;
		mrb_protect_error(mrb, scan_body, &a, &failed);
		mrb_gc_arena_restore(mrb, ai);
		if (!failed) { used = a.used; break; }
		if (!ran_short || eof) break;   /* bad data: the load below says what is wrong */
		want *= 4;
	}

	size_t n = used ? used : (size_t)RSTRING_LEN(buf), got;
	uint64_t pt = prof_enter();
	mrb_value v = marshal_load_bytes(mrb, (const uint8_t*)RSTRING_PTR(buf), n, &got);
	prof_leave(PROF_MARSHAL_LOAD, pt, NULL);
	mrb_funcall(mrb, src, "pos=", 1, mrb_int_value(mrb, pos + (mrb_int)got));
	if (p)
	{
		int i = hint >= 0 ? hint : io_hint_next++ % 8;
		snprintf(io_hint[i].path, sizeof(io_hint[i].path), "%s", p);
		io_hint[i].pos = pos;
		io_hint[i].used = got;
	}
	u64 ms = osGetTime() - t0;
	if (ms >= 200)
		log_printf("Marshal.load from a file: %ld KB read for %ld KB, %llu ms\n", (long)(RSTRING_LEN(buf) / 1024), (long)(got / 1024), ms);
	return v;
}

static mrb_value m_load(mrb_state* mrb, mrb_value self)
{
	mrb_value src, proc = mrb_nil_value();
	mrb_get_args(mrb, "o|o", &src, &proc);
	if (!mrb_nil_p(proc)) rgss_warn_once("Marshal.load with a proc");

	if (mrb_string_p(src))
	{
		uint64_t pt = prof_enter();
		mrb_value v = rgss_marshal_load(mrb, src);
		prof_leave(PROF_MARSHAL_LOAD, pt, NULL);
		return v;
	}

	if (!mrb_respond_to(mrb, src, mrb_intern_lit(mrb, "read")))
		mrb_raise(mrb, E_TYPE_ERROR, "instance of IO needed");
	mrb_value pos = mrb_respond_to(mrb, src, mrb_intern_lit(mrb, "pos")) ? mrb_funcall(mrb, src, "pos", 0) : mrb_nil_value();
	if (mrb_integer_p(pos) && mrb_respond_to(mrb, src, mrb_intern_lit(mrb, "pos="))) return load_io(mrb, src, mrb_integer(pos));
	mrb_value data = mrb_funcall(mrb, src, "read", 0);
	if (!mrb_string_p(data) || RSTRING_LEN(data) == 0) mrb_raise(mrb, mrb_class_get(mrb, "EOFError"), "end of file reached");
	size_t used;
	uint64_t pt = prof_enter();
	mrb_value v = marshal_load_bytes(mrb, (const uint8_t*)RSTRING_PTR(data), RSTRING_LEN(data), &used);
	prof_leave(PROF_MARSHAL_LOAD, pt, NULL);
	if (mrb_integer_p(pos))
		mrb_funcall(mrb, src, "pos=", 1, mrb_int_value(mrb, mrb_integer(pos) + (mrb_int)used));
	return v;
}

/* ================================================================ dump */

typedef struct
{
	uintptr_t key;
	int32_t index;
} MapEntry;

/* Open-addressing map from object identity (or symbol) to its number. */
typedef struct
{
	MapEntry* slots;
	size_t cap, count;
	int32_t next;
} IdMap;

static void idmap_free(mrb_state* mrb, void* p)
{
	IdMap* m = p;
	if (m) free(m->slots);
	free(m);
}

static const mrb_data_type idmap_type = { "MarshalIdMap", idmap_free };

static size_t idmap_hash(uintptr_t k) { return (size_t)((k >> 3) * 2654435761u); }

static int32_t idmap_find(IdMap* m, uintptr_t key)
{
	if (!m->cap) return -1;
	for (size_t i = idmap_hash(key) & (m->cap - 1);; i = (i + 1) & (m->cap - 1))
	{
		if (m->slots[i].index < 0) return -1;
		if (m->slots[i].key == key) return m->slots[i].index;
	}
}

static void idmap_add(mrb_state* mrb, IdMap* m, uintptr_t key)
{
	if ((m->count + 1) * 2 > m->cap)
	{
		size_t old_cap = m->cap;
		MapEntry* old = m->slots;
		size_t cap = old_cap ? old_cap * 2 : 256;
		m->slots = mrb_malloc(mrb, cap * sizeof(MapEntry));   /* raises (map untouched) on failure */
		m->cap = cap;
		for (size_t i = 0; i < m->cap; i++) m->slots[i].index = -1;
		for (size_t i = 0; i < old_cap; i++)
			if (old[i].index >= 0)
			{
				size_t j = idmap_hash(old[i].key) & (m->cap - 1);
				while (m->slots[j].index >= 0) j = (j + 1) & (m->cap - 1);
				m->slots[j] = old[i];
			}
		free(old);
	}
	size_t j = idmap_hash(key) & (m->cap - 1);
	while (m->slots[j].index >= 0) j = (j + 1) & (m->cap - 1);
	m->slots[j].key = key;
	m->slots[j].index = m->next++;
	m->count++;
}

static IdMap* idmap_new(mrb_state* mrb, mrb_value* holder)
{
	IdMap* m = mrb_calloc(mrb, 1, sizeof(IdMap));
	*holder = mrb_obj_value(mrb_data_object_alloc(mrb, mrb->object_class, m, &idmap_type));
	return m;
}

typedef struct
{
	mrb_state* mrb;
	mrb_value out;
	IdMap *objects, *syms;
	int depth, limit;
} Dumper;

static uintptr_t identity(mrb_value v)
{
	uintptr_t k;
	memcpy(&k, &v, sizeof(k) < sizeof(v) ? sizeof(k) : sizeof(v));
	return k;
}

static void w_byte(Dumper* D, int c)
{
	char b = (char)c;
	mrb_str_cat(D->mrb, D->out, &b, 1);
}

static void w_long(Dumper* D, int64_t x)
{
	char buf[9];
	int n;
	if (x == 0) { w_byte(D, 0); return; }
	if (x > 0 && x < 123) { w_byte(D, (int)x + 5); return; }
	if (x < 0 && x > -124) { w_byte(D, (int)((x - 5) & 0xff)); return; }
	for (n = 1; n <= 8; n++)
	{
		buf[n] = (char)(x & 0xff);
		x >>= 8;
		if (x == 0) { buf[0] = (char)n; break; }
		if (x == -1) { buf[0] = (char)-n; break; }
	}
	mrb_str_cat(D->mrb, D->out, buf, n + 1);
}

static void w_bytes(Dumper* D, const char* s, size_t len)
{
	w_long(D, (int64_t)len);
	mrb_str_cat(D->mrb, D->out, s, len);
}

static void w_symbol(Dumper* D, mrb_sym sym)
{
	int32_t i = idmap_find(D->syms, sym);
	if (i >= 0)
	{
		w_byte(D, ';');
		w_long(D, i);
		return;
	}
	mrb_int len;
	const char* name = mrb_sym_name_len(D->mrb, sym, &len);
	bool ascii = true;
	for (mrb_int k = 0; k < len; k++) if ((unsigned char)name[k] >= 0x80) ascii = false;
	if (!ascii) w_byte(D, 'I');
	w_byte(D, ':');
	w_bytes(D, name, (size_t)len);
	idmap_add(D->mrb, D->syms, sym);
	if (!ascii)
	{
		w_long(D, 1);
		w_symbol(D, mrb_intern_lit(D->mrb, "E"));
		w_byte(D, 'T');
	}
}

static void w_class_name(Dumper* D, int type, struct RClass* c)
{
	mrb_state* mrb = D->mrb;
	struct RClass* real = mrb_class_real(c);
	const char* name = mrb_class_name(D->mrb, real);
	if (!name || name[0] == '#')
		mrb_raisef(D->mrb, E_TYPE_ERROR, "can't dump anonymous class %s", name ? name : "?");
	if (type) w_byte(D, type);
	w_symbol(D, mrb_intern_cstr(D->mrb, name));
}

static void w_object(Dumper* D, mrb_value v);

static void w_float(Dumper* D, double d)
{
	char buf[32];
	if (isnan(d)) strcpy(buf, "nan");
	else if (isinf(d)) strcpy(buf, d < 0 ? "-inf" : "inf");
	else if (d == 0) strcpy(buf, signbit(d) ? "-0" : "0");
	else
	{
		/* MRI's layout (w_float): the shortest round-tripping digits, then either plain
		 * ("1.5", "0.001") or "d.ddde<exp>" ("1e2", "1e-7"). Matching it keeps saves identical. */
		char e[40];
		for (int prec = 0; prec <= 16; prec++)
		{
			snprintf(e, sizeof(e), "%.*e", prec, fabs(d));
			if (strtod(e, NULL) == fabs(d)) break;
		}
		char digits[24];
		int nd = 0;
		const char* q = e;
		for (; *q && *q != 'e'; q++) if (*q >= '0' && *q <= '9') digits[nd++] = *q;
		int decpt = atoi(q + 1) + 1;
		while (nd > 1 && digits[nd - 1] == '0') nd--;
		digits[nd] = 0;

		int len = 0;
		if (d < 0) buf[len++] = '-';
		if (decpt < -3 || decpt > nd)
		{
			buf[len++] = digits[0];
			if (nd > 1)
			{
				buf[len++] = '.';
				memcpy(buf + len, digits + 1, nd - 1);
				len += nd - 1;
			}
			len += snprintf(buf + len, sizeof(buf) - len, "e%d", decpt - 1);
		}
		else if (decpt > 0)
		{
			memcpy(buf + len, digits, decpt);
			len += decpt;
			if (nd > decpt)
			{
				buf[len++] = '.';
				memcpy(buf + len, digits + decpt, nd - decpt);
				len += nd - decpt;
			}
		}
		else
		{
			buf[len++] = '0';
			buf[len++] = '.';
			memset(buf + len, '0', -decpt);
			len -= decpt;
			memcpy(buf + len, digits, nd);
			len += nd;
		}
		buf[len] = 0;
	}
	w_byte(D, 'f');
	w_bytes(D, buf, strlen(buf));
}

static void w_bignum(Dumper* D, mrb_value v)
{
	mrb_state* mrb = D->mrb;
	mrb_value hex = mrb_integer_to_str(mrb, v, 16);
	const char* s = RSTRING_PTR(hex);
	mrb_int len = RSTRING_LEN(hex);
	bool neg = len > 0 && s[0] == '-';
	if (neg) { s++; len--; }
	/* Hex digits (most significant first) -> little-endian bytes, padded to whole 16-bit words. */
	size_t nbytes = (size_t)(len + 1) / 2;
	size_t words = (nbytes + 1) / 2;
	mrb_value bytes = mrb_str_new(mrb, NULL, words * 2);
	char* b = RSTRING_PTR(bytes);
	memset(b, 0, words * 2);
	for (mrb_int i = 0; i < len; i++)
	{
		char ch = s[len - 1 - i];
		int d = ch <= '9' ? ch - '0' : (ch | 0x20) - 'a' + 10;
		b[i / 2] |= (char)(d << (4 * (i & 1)));
	}
	w_byte(D, 'l');
	w_byte(D, neg ? '-' : '+');
	w_long(D, (int64_t)words);
	mrb_str_cat(mrb, D->out, b, words * 2);
}

static int w_ivar_count(mrb_state* mrb, mrb_sym sym, mrb_value val, void* p)
{
	(*(int64_t*)p)++;
	return 0;
}

static int w_ivar(mrb_state* mrb, mrb_sym sym, mrb_value val, void* p)
{
	Dumper* D = p;
	w_symbol(D, sym);
	w_object(D, val);
	return 0;
}

static int w_hash_pair(mrb_state* mrb, mrb_value key, mrb_value val, void* p)
{
	Dumper* D = p;
	w_object(D, key);
	w_object(D, val);
	return 0;
}

static void w_object(Dumper* D, mrb_value v)
{
	mrb_state* mrb = D->mrb;
	if (D->limit >= 0 && D->depth > D->limit) mrb_raise(mrb, E_ARGUMENT_ERROR, "exceed depth limit");

	if (mrb_nil_p(v)) { w_byte(D, '0'); return; }
	if (mrb_true_p(v)) { w_byte(D, 'T'); return; }
	if (mrb_false_p(v)) { w_byte(D, 'F'); return; }
	if (mrb_symbol_p(v)) { w_symbol(D, mrb_symbol(v)); return; }
	if (mrb_integer_p(v))
	{
		mrb_int n = mrb_integer(v);
		if (n >= -(1 << 30) && n < (1 << 30)) { w_byte(D, 'i'); w_long(D, n); return; }
	}

	int32_t link = idmap_find(D->objects, identity(v));
	if (link >= 0)
	{
		w_byte(D, '@');
		w_long(D, link);
		return;
	}
	idmap_add(D->mrb, D->objects, identity(v));
	D->depth++;
	int arena = mrb_gc_arena_save(mrb);

	if (mrb_integer_p(v) || mrb_bigint_p(v)) w_bignum(D, v);
	else if (mrb_float_p(v)) w_float(D, mrb_float(v));
	else if (mrb_respond_to(mrb, v, mrb_intern_lit(mrb, "_dump")))
	{
		mrb_value data = mrb_funcall(mrb, v, "_dump", 1, mrb_fixnum_value(-1));
		if (!mrb_string_p(data)) mrb_raise(mrb, E_TYPE_ERROR, "_dump() must return string");
		w_class_name(D, 'u', mrb_obj_class(mrb, v));
		w_bytes(D, RSTRING_PTR(data), RSTRING_LEN(data));
	}
	else if (mrb_respond_to(mrb, v, mrb_intern_lit(mrb, "marshal_dump")))
	{
		mrb_value data = mrb_funcall(mrb, v, "marshal_dump", 0);
		w_class_name(D, 'U', mrb_obj_class(mrb, v));
		w_object(D, data);
	}
	else
	{
		switch (mrb_type(v))
		{
		case MRB_TT_STRING:
		{
			struct RClass* c = mrb_obj_class(mrb, v);
			w_byte(D, 'I');
			if (c != mrb->string_class) w_class_name(D, 'C', c);
			w_byte(D, '"');
			w_bytes(D, RSTRING_PTR(v), RSTRING_LEN(v));
			w_long(D, 1);
			w_symbol(D, mrb_intern_lit(mrb, "E"));
			w_byte(D, 'T');
			break;
		}
		case MRB_TT_ARRAY:
		{
			struct RClass* c = mrb_obj_class(mrb, v);
			if (c != mrb->array_class) w_class_name(D, 'C', c);
			w_byte(D, '[');
			w_long(D, RARRAY_LEN(v));
			for (mrb_int i = 0; i < RARRAY_LEN(v); i++) w_object(D, RARRAY_PTR(v)[i]);
			break;
		}
		case MRB_TT_HASH:
		{
			struct RClass* c = mrb_obj_class(mrb, v);
			if (mrb_test(mrb_funcall(mrb, v, "default_proc", 0)))
				mrb_raise(mrb, E_TYPE_ERROR, "can't dump hash with default proc");
			mrb_value def = mrb_funcall(mrb, v, "default", 0);
			if (c != mrb->hash_class) w_class_name(D, 'C', c);
			w_byte(D, mrb_nil_p(def) ? '{' : '}');
			w_long(D, mrb_hash_size(mrb, v));
			mrb_hash_foreach(mrb, mrb_hash_ptr(v), w_hash_pair, D);
			if (!mrb_nil_p(def)) w_object(D, def);
			break;
		}
		case MRB_TT_RANGE:
		{
			w_class_name(D, 'o', mrb->range_class);
			w_long(D, 3);
			w_symbol(D, mrb_intern_lit(mrb, "excl"));
			w_object(D, mrb_bool_value(mrb_range_excl_p(mrb, v)));
			w_symbol(D, mrb_intern_lit(mrb, "begin"));
			w_object(D, mrb_range_beg(mrb, v));
			w_symbol(D, mrb_intern_lit(mrb, "end"));
			w_object(D, mrb_range_end(mrb, v));
			break;
		}
		case MRB_TT_CLASS:
		case MRB_TT_MODULE:
		{
			const char* name = mrb_class_name(mrb, mrb_class_ptr(v));
			if (!name || name[0] == '#') mrb_raise(mrb, E_TYPE_ERROR, "can't dump anonymous class");
			w_byte(D, mrb_type(v) == MRB_TT_CLASS ? 'c' : 'm');
			w_bytes(D, name, strlen(name));
			break;
		}
		case MRB_TT_STRUCT:
		{
			mrb_value members = mrb_funcall(mrb, v, "members", 0);
			mrb_value values = mrb_funcall(mrb, v, "to_a", 0);
			w_class_name(D, 'S', mrb_obj_class(mrb, v));
			w_long(D, RARRAY_LEN(members));
			for (mrb_int i = 0; i < RARRAY_LEN(members); i++)
			{
				w_symbol(D, mrb_symbol(RARRAY_PTR(members)[i]));
				w_object(D, RARRAY_PTR(values)[i]);
			}
			break;
		}
		case MRB_TT_OBJECT:
		{
			int64_t n = 0;
			mrb_iv_foreach(mrb, v, w_ivar_count, &n);
			w_class_name(D, 'o', mrb_obj_class(mrb, v));
			w_long(D, n);
			mrb_iv_foreach(mrb, v, w_ivar, D);
			break;
		}
		default:
			mrb_raisef(mrb, E_TYPE_ERROR, "no _dump_data is defined for class %s", mrb_obj_classname(mrb, v));
		}
	}

	mrb_gc_arena_restore(mrb, arena);
	D->depth--;
}

mrb_value rgss_marshal_dump(mrb_state* mrb, mrb_value obj)
{
	mrb_value objs_holder, syms_holder;
	Dumper D = { mrb, mrb_str_new_capa(mrb, 256), NULL, NULL, 0, -1 };
	D.objects = idmap_new(mrb, &objs_holder);
	D.syms = idmap_new(mrb, &syms_holder);
	w_byte(&D, MARSHAL_MAJOR);
	w_byte(&D, MARSHAL_MINOR);
	w_object(&D, obj);
	return D.out;
}

/* Marshal.dump(obj, io = nil, limit = -1) */
static mrb_value m_dump(mrb_state* mrb, mrb_value self)
{
	mrb_value obj, a1 = mrb_nil_value(), a2 = mrb_nil_value();
	mrb_int argc = mrb_get_args(mrb, "o|oo", &obj, &a1, &a2);
	mrb_value io = mrb_nil_value();
	if (argc >= 2 && !mrb_integer_p(a1)) io = a1;
	uint64_t t0 = svcGetSystemTick();
	mrb_value str = rgss_marshal_dump(mrb, obj);
	unsigned ms = (unsigned)((svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000));
	if (ms >= 1000) log_printf("Marshal.dump: %u KB took %u ms\n", (unsigned)(RSTRING_LEN(str) / 1024), ms);
	if (mrb_nil_p(io)) return str;
	mrb_funcall(mrb, io, "write", 1, str);
	return io;
}

void rgss_init_marshal(mrb_state* mrb)
{
	struct RClass* m = mrb_define_module(mrb, "Marshal");
	mrb_define_module_function(mrb, m, "load", m_load, MRB_ARGS_ARG(1, 1));
	mrb_define_module_function(mrb, m, "restore", m_load, MRB_ARGS_ARG(1, 1));
	mrb_define_module_function(mrb, m, "dump", m_dump, MRB_ARGS_ARG(1, 2));
	mrb_define_module_function(mrb, m, "__lazy_list", m_lazy_list, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, m, "__lazy_size", m_lazy_size, MRB_ARGS_REQ(1));
	mrb_define_const(mrb, m, "MAJOR_VERSION", mrb_fixnum_value(MARSHAL_MAJOR));
	mrb_define_const(mrb, m, "MINOR_VERSION", mrb_fixnum_value(MARSHAL_MINOR));
}

#endif
