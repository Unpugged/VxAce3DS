/* Table: RGSS's 1-3 dimensional array of 16-bit integers (map tiles, parameters, ...). */
#ifdef HAVE_MRUBY

#include <stdlib.h>
#include <string.h>

#include <mruby.h>
#include <mruby/class.h>
#include <mruby/data.h>
#include <mruby/string.h>

#include "rgss/binding.h"

typedef RgssTable Table;

static void table_free(mrb_state* mrb, void* p)
{
	Table* t = p;
	if (t) free(t->data);
	free(t);
}

static const mrb_data_type table_type = { "Table", table_free };

static Table* table_get(mrb_state* mrb, mrb_value self)
{
	Table* t = DATA_GET_PTR(mrb, self, &table_type, Table);
	if (!t) mrb_raise(mrb, E_TYPE_ERROR, "uninitialized Table");
	return t;
}

RgssTable* rgss_table_get(mrb_state* mrb, mrb_value v)
{
	if (mrb_nil_p(v)) return NULL;
	return table_get(mrb, v);
}

static int16_t* table_alloc(mrb_state* mrb, int x, int y, int z)
{
	size_t n = (size_t)x * y * z;
	/* mrb_calloc evicts cached bitmaps and runs the GC before giving up, and raises rather than
	 * returning NULL; the result is still free()-able (see mrb_basic_alloc_func in bitmap.c). */
	return mrb_calloc(mrb, n ? n : 1, sizeof(int16_t));
}

/* Reads (xsize[, ysize[, zsize]]) into t's sizes; returns the dimension count. */
static int table_sizes(mrb_state* mrb, int* x, int* y, int* z)
{
	mrb_int a = 0, b = 1, c = 1;
	int argc = (int)mrb_get_args(mrb, "i|ii", &a, &b, &c);
	*x = a > 0 ? (int)a : 0;
	*y = b > 0 ? (int)b : 0;
	*z = c > 0 ? (int)c : 0;
	return argc;
}

static mrb_value tb_init(mrb_state* mrb, mrb_value self)
{
	int x, y, z;
	int dim = table_sizes(mrb, &x, &y, &z);
	Table* t = mrb_calloc(mrb, 1, sizeof(Table));
	int16_t* data = table_alloc(mrb, x, y, z);   /* may raise: t leaks (a few bytes) but self stays valid */
	Table* old = DATA_PTR(self);
	if (old) table_free(mrb, old);
	*t = (Table){ dim, x, y, z, data };
	mrb_data_init(self, t, &table_type);
	return self;
}

static mrb_value tb_resize(mrb_state* mrb, mrb_value self)
{
	Table* t = table_get(mrb, self);
	int x, y, z;
	int dim = table_sizes(mrb, &x, &y, &z);
	int16_t* d = table_alloc(mrb, x, y, z);
	for (int k = 0; k < z && k < t->zsize; k++)
		for (int j = 0; j < y && j < t->ysize; j++)
			for (int i = 0; i < x && i < t->xsize; i++)
				d[i + x * (j + y * k)] = t->data[i + t->xsize * (j + t->ysize * k)];
	free(t->data);
	t->data = d;
	t->dim = dim;
	t->xsize = x; t->ysize = y; t->zsize = z;
	return mrb_nil_value();
}

static mrb_value tb_xsize(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(table_get(mrb, self)->xsize); }
static mrb_value tb_ysize(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(table_get(mrb, self)->ysize); }
static mrb_value tb_zsize(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(table_get(mrb, self)->zsize); }

/* Index of (x, y, z) from the argument list, or -1 if out of range. */
static long table_index(mrb_state* mrb, Table* t, const mrb_value* argv, mrb_int argc)
{
	mrb_int c[3] = { 0, 0, 0 };
	for (mrb_int i = 0; i < argc && i < 3; i++) c[i] = (mrb_int)rgss_num(mrb, argv[i]);
	if (c[0] < 0 || c[0] >= t->xsize || c[1] < 0 || c[1] >= t->ysize || c[2] < 0 || c[2] >= t->zsize) return -1;
	return (long)(c[0] + (mrb_int)t->xsize * (c[1] + (mrb_int)t->ysize * c[2]));
}

static mrb_value tb_aref(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	Table* t = table_get(mrb, self);
	if (argc != t->dim) mrb_raisef(mrb, E_ARGUMENT_ERROR, "wrong number of arguments (%d for %d)", (int)argc, t->dim);
	long i = table_index(mrb, t, argv, argc);
	return i < 0 ? mrb_nil_value() : mrb_fixnum_value(t->data[i]);
}

static mrb_value tb_aset(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	Table* t = table_get(mrb, self);
	if (argc != t->dim + 1) mrb_raisef(mrb, E_ARGUMENT_ERROR, "wrong number of arguments (%d for %d)", (int)argc, t->dim + 1);
	long i = table_index(mrb, t, argv, argc - 1);
	mrb_value v = argv[argc - 1];
	if (i >= 0) t->data[i] = (int16_t)(mrb_int)rgss_num(mrb, v);
	return v;
}

static void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static uint32_t get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* Marshal form: dim, xsize, ysize, zsize, count as int32, then the int16 values (little-endian). */
static mrb_value tb_dump(mrb_state* mrb, mrb_value self)
{
	Table* t = table_get(mrb, self);
	size_t n = (size_t)t->xsize * t->ysize * t->zsize;
	mrb_value s = mrb_str_new(mrb, NULL, 20 + n * 2);
	uint8_t* p = (uint8_t*)RSTRING_PTR(s);
	put32(p, t->dim); put32(p + 4, t->xsize); put32(p + 8, t->ysize); put32(p + 12, t->zsize); put32(p + 16, (uint32_t)n);
	for (size_t i = 0; i < n; i++) { p[20 + i * 2] = (uint8_t)t->data[i]; p[21 + i * 2] = (uint8_t)((uint16_t)t->data[i] >> 8); }
	return s;
}

static mrb_value tb_load(mrb_state* mrb, mrb_value cls)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	const uint8_t* p = (const uint8_t*)RSTRING_PTR(s);
	size_t len = RSTRING_LEN(s);
	if (len < 20) mrb_raise(mrb, E_ARGUMENT_ERROR, "bad Table data");
	Table hdr = { 0 };
	Table* t = &hdr;
	t->dim = (int)get32(p);
	t->xsize = (int)get32(p + 4);
	t->ysize = (int)get32(p + 8);
	t->zsize = (int)get32(p + 12);
	size_t n = get32(p + 16);
	if (t->xsize < 0 || t->ysize < 0 || t->zsize < 0 || n != (size_t)t->xsize * t->ysize * t->zsize || len < 20 + n * 2)
		mrb_raise(mrb, E_ARGUMENT_ERROR, "bad Table data");
	/* Wrap first, so if an allocation below raises (out of memory) the GC still frees what exists.
	 * These may run the GC, which doesn't move the string, so p stays valid. */
	struct RData* obj = mrb_data_object_alloc(mrb, mrb_class_ptr(cls), NULL, &table_type);
	t = mrb_calloc(mrb, 1, sizeof(Table));
	*t = hdr;
	t->data = NULL;
	obj->data = t;
	t->data = mrb_malloc(mrb, n ? n * 2 : 2);
	for (size_t i = 0; i < n; i++) t->data[i] = (int16_t)(p[20 + i * 2] | p[21 + i * 2] << 8);
	return mrb_obj_value(obj);
}

static mrb_value tb_copy(mrb_state* mrb, mrb_value self)
{
	Table* src = table_get(mrb, mrb_get_arg1(mrb));
	Table* t = mrb_calloc(mrb, 1, sizeof(Table));
	*t = *src;
	size_t n = (size_t)t->xsize * t->ysize * t->zsize;
	t->data = table_alloc(mrb, t->xsize, t->ysize, t->zsize);   /* may raise: t leaks, but nothing dangles */
	memcpy(t->data, src->data, n * 2);
	mrb_data_init(self, t, &table_type);
	return self;
}

void rgss_init_table(mrb_state* mrb)
{
	struct RClass* c = mrb_define_class(mrb, "Table", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", tb_init, MRB_ARGS_ARG(1, 2));
	mrb_define_method(mrb, c, "initialize_copy", tb_copy, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "resize", tb_resize, MRB_ARGS_ARG(1, 2));
	mrb_define_method(mrb, c, "xsize", tb_xsize, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "ysize", tb_ysize, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "zsize", tb_zsize, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "[]", tb_aref, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "[]=", tb_aset, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "_dump", tb_dump, MRB_ARGS_OPT(1));
	mrb_define_class_method(mrb, c, "_load", tb_load, MRB_ARGS_REQ(1));
}

#endif
