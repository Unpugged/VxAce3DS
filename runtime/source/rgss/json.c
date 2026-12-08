/* Native stand-in for game_guy's pure-Ruby JSON decoder ("JSON.decode"), which many VX Ace
 * games ship (LonaRPG: Data/Scripts/101_jsonEnDecoder.rb). The Ruby version walks the text one
 * character at a time, allocating a String per character, and character indexing into a UTF-8
 * string is linear in mruby, so parsing is quadratic: it dominates loading on the 3DS.
 *
 * This reproduces that script's behaviour, quirks included, so games see the same values:
 *   - strings are raw bytes up to the next '"' (no escape handling);
 *   - "//" starts a comment that runs to the end of the line;
 *   - numbers take every digit and '.' up to the next {}:,[] and ignore anything else;
 *     a '-' anywhere first makes the number negative.
 * The one deliberate difference: '\r' counts as whitespace (the Ruby version only works on
 * text that File's text mode has already stripped of CR). source/ruby/60_compat.rb installs it in place of JSON.decode. */
#include <stdlib.h>
#include <string.h>

#include <mruby.h>
#include <mruby/array.h>
#include <mruby/hash.h>
#include <mruby/string.h>

#include "binding.h"
#include "log.h"

const char* rgss_last_read_path(void);

enum
{
	T_NONE, T_CURLY_OPEN, T_CURLY_CLOSED, T_SQUARED_OPEN, T_SQUARED_CLOSED,
	T_COLON, T_COMMA, T_STRING, T_NUMBER, T_TRUE, T_FALSE, T_NULL
};

typedef struct
{
	mrb_state* mrb;
	const char* s;
	mrb_int len;
	mrb_int i;
	int depth;
} Parser;

static mrb_value parse(Parser* p);

static int next_token(Parser* p)
{
	for (;;)
	{
		if (p->i >= p->len) return T_NONE;
		char c = p->s[p->i++];
		switch (c)
		{
		case '0': case '1': case '2': case '3': case '4': case '5': case '6': case '7':
		case '8': case '9': case '-': case '.':
			return T_NUMBER;
		case '{': return T_CURLY_OPEN;
		case '}': return T_CURLY_CLOSED;
		case '"': return T_STRING;
		case ',': return T_COMMA;
		case '[': return T_SQUARED_OPEN;
		case ']': return T_SQUARED_CLOSED;
		case ':': return T_COLON;
		case ' ': case '\n': case '\t': case '\r':
			continue;
		case '/':
			if (p->i < p->len && p->s[p->i] == '/')
			{
				while (p->i < p->len && p->s[p->i] != '\n') p->i++;
				continue;
			}
			break;
		}
		p->i--;
		mrb_int left = p->len - p->i;
		if (left >= 5 && memcmp(p->s + p->i, "false", 5) == 0) { p->i += 5; return T_FALSE; }
		if (left >= 4 && memcmp(p->s + p->i, "true", 4) == 0) { p->i += 4; return T_TRUE; }
		if (left >= 4 && memcmp(p->s + p->i, "null", 4) == 0) { p->i += 4; return T_NULL; }
		return T_NONE;
	}
}

/* Called with the opening quote already consumed. nil if the text ends first. */
static mrb_value parse_string(Parser* p)
{
	mrb_int start = p->i;
	while (p->i < p->len)
	{
		if (p->s[p->i++] == '"') return mrb_str_new(p->mrb, p->s + start, p->i - 1 - start);
	}
	return mrb_nil_value();
}

static mrb_value parse_number(Parser* p)
{
	p->i--;
	char buf[64];
	int n = 0;
	mrb_bool negative = FALSE, decimal = FALSE;
	while (p->i < p->len)
	{
		char c = p->s[p->i++];
		if (c == '{' || c == '}' || c == ':' || c == ',' || c == '[' || c == ']')
		{
			p->i--;
			break;
		}
		if ((c >= '0' && c <= '9') || c == '.')
		{
			if (decimal && c == '.') mrb_raise(p->mrb, mrb_class_get(p->mrb, "RuntimeError"), "Number Format error");
			if (c == '.') decimal = TRUE;
			if (n < (int)sizeof(buf) - 1) buf[n++] = c;
		}
		else if (c == '-')
		{
			if (n != 0) mrb_raise(p->mrb, mrb_class_get(p->mrb, "RuntimeError"), "Number Format error");
			negative = TRUE;
		}
	}
	buf[n] = 0;
	if (decimal)
	{
		double d = strtod(buf, NULL);
		return mrb_float_value(p->mrb, negative ? -d : d);
	}
	long long v = strtoll(buf, NULL, 10);
	if (negative) v = -v;
	if (v < MRB_INT_MIN || v > MRB_INT_MAX) return mrb_float_value(p->mrb, (mrb_float)v);
	return mrb_fixnum_value((mrb_int)v);
}

static mrb_value parse_object(Parser* p)
{
	mrb_value obj = mrb_hash_new(p->mrb);
	int ai = mrb_gc_arena_save(p->mrb);
	for (;;)
	{
		int t = next_token(p);
		if (t == T_CURLY_CLOSED) break;
		if (t == T_NONE) return mrb_nil_value();
		if (t == T_COMMA) continue;
		mrb_value name = parse_string(p);
		if (mrb_nil_p(name)) return mrb_nil_value();
		if (next_token(p) != T_COLON) return mrb_nil_value();
		mrb_value value = parse(p);
		mrb_hash_set(p->mrb, obj, name, value);
		mrb_gc_arena_restore(p->mrb, ai);
	}
	return obj;
}

static mrb_value parse_array(Parser* p)
{
	mrb_value obj = mrb_ary_new(p->mrb);
	int ai = mrb_gc_arena_save(p->mrb);
	for (;;)
	{
		int t = next_token(p);
		if (t == T_SQUARED_CLOSED) break;
		if (t == T_COMMA) continue;
		if (t == T_NONE) break;   /* the Ruby version loops forever here */
		if (t == T_NULL) mrb_ary_push(p->mrb, obj, mrb_nil_value());
		else if (t == T_TRUE) mrb_ary_push(p->mrb, obj, mrb_true_value());
		else if (t == T_FALSE) mrb_ary_push(p->mrb, obj, mrb_false_value());
		else
		{
			p->i--;
			mrb_ary_push(p->mrb, obj, parse(p));
		}
		mrb_gc_arena_restore(p->mrb, ai);
	}
	return obj;
}

static mrb_value parse(Parser* p)
{
	if (++p->depth > 512) mrb_raise(p->mrb, mrb_class_get(p->mrb, "RuntimeError"), "JSON nested too deeply");
	mrb_value r = mrb_nil_value();
	while (p->i < p->len)
	{
		int t = next_token(p);
		if (t == T_NONE) break;
		if (t == T_NUMBER) { r = parse_number(p); break; }
		if (t == T_CURLY_OPEN) { r = parse_object(p); break; }
		if (t == T_STRING) { r = parse_string(p); break; }
		if (t == T_SQUARED_OPEN) { r = parse_array(p); break; }
		if (t == T_TRUE) { r = mrb_true_value(); break; }
		if (t == T_FALSE) { r = mrb_false_value(); break; }
		if (t == T_NULL) break;
	}
	p->depth--;
	return r;
}

static mrb_value json_decode(mrb_state* mrb, mrb_value self)
{
	mrb_value str;
	mrb_get_args(mrb, "S", &str);
	Parser p = { mrb, RSTRING_PTR(str), RSTRING_LEN(str), 0, 0 };
	/* Keep the source alive and unmoved while parsing (parse may allocate and run GC). */
	mrb_value keep = mrb_str_dup(mrb, str);
	p.s = RSTRING_PTR(keep);
	p.len = RSTRING_LEN(keep);
	mrb_value r = parse(&p);
	if (mrb_nil_p(r))
	{
		/* Diagnostic: name the input that decoded to nil (usually empty or cut-off text). */
		char head[49];
		mrb_int n = p.len < 48 ? p.len : 48;
		for (mrb_int i = 0; i < n; i++) head[i] = (p.s[i] >= 32 && p.s[i] < 127) ? p.s[i] : '.';
		head[n] = 0;
		log_printf("JSON.decode gave nil: len=%d stopped at %d, last File#read %s, starts \"%s\"\n",
			(int)p.len, (int)p.i, rgss_last_read_path(), head);
	}
	return r;
}

void rgss_init_json(mrb_state* mrb)
{
	struct RClass* m = mrb_define_module(mrb, "VxAce3DS");
	mrb_define_module_function(mrb, m, "json_decode", json_decode, MRB_ARGS_REQ(1));
}
