/*
 * String#crypt: the traditional Unix DES crypt(3) that Ruby 1.9 on Windows has (its missing/crypt.c).
 * Games use it as a hash, for example to check that a patch file is genuine, so the result must be
 * the same as on the PC: 2 salt characters and 11 characters from 25 DES encryptions of zero with
 * the password as key. Written out bit by bit after the classic V7 Unix version; it's called rarely.
 */
#include <stdint.h>
#include <string.h>

static const uint8_t IP[64] = {
	58,50,42,34,26,18,10,2, 60,52,44,36,28,20,12,4, 62,54,46,38,30,22,14,6, 64,56,48,40,32,24,16,8,
	57,49,41,33,25,17,9,1,  59,51,43,35,27,19,11,3, 61,53,45,37,29,21,13,5, 63,55,47,39,31,23,15,7 };
static const uint8_t FP[64] = {
	40,8,48,16,56,24,64,32, 39,7,47,15,55,23,63,31, 38,6,46,14,54,22,62,30, 37,5,45,13,53,21,61,29,
	36,4,44,12,52,20,60,28, 35,3,43,11,51,19,59,27, 34,2,42,10,50,18,58,26, 33,1,41,9,49,17,57,25 };
static const uint8_t PC1_C[28] = { 57,49,41,33,25,17,9,1,58,50,42,34,26,18,10,2,59,51,43,35,27,19,11,3,60,52,44,36 };
static const uint8_t PC1_D[28] = { 63,55,47,39,31,23,15,7,62,54,46,38,30,22,14,6,61,53,45,37,29,21,13,5,28,20,12,4 };
static const uint8_t SHIFTS[16] = { 1,1,2,2,2,2,2,2,1,2,2,2,2,2,2,1 };
static const uint8_t PC2_C[24] = { 14,17,11,24,1,5,3,28,15,6,21,10,23,19,12,4,26,8,16,7,27,20,13,2 };
static const uint8_t PC2_D[24] = { 41,52,31,37,47,55,30,40,51,45,33,48,44,49,39,56,34,53,46,42,50,36,29,32 };
static const uint8_t E0[48] = {
	32,1,2,3,4,5, 4,5,6,7,8,9, 8,9,10,11,12,13, 12,13,14,15,16,17,
	16,17,18,19,20,21, 20,21,22,23,24,25, 24,25,26,27,28,29, 28,29,30,31,32,1 };
static const uint8_t S[8][64] = {
	{ 14,4,13,1,2,15,11,8,3,10,6,12,5,9,0,7, 0,15,7,4,14,2,13,1,10,6,12,11,9,5,3,8,
	  4,1,14,8,13,6,2,11,15,12,9,7,3,10,5,0, 15,12,8,2,4,9,1,7,5,11,3,14,10,0,6,13 },
	{ 15,1,8,14,6,11,3,4,9,7,2,13,12,0,5,10, 3,13,4,7,15,2,8,14,12,0,1,10,6,9,11,5,
	  0,14,7,11,10,4,13,1,5,8,12,6,9,3,2,15, 13,8,10,1,3,15,4,2,11,6,7,12,0,5,14,9 },
	{ 10,0,9,14,6,3,15,5,1,13,12,7,11,4,2,8, 13,7,0,9,3,4,6,10,2,8,5,14,12,11,15,1,
	  13,6,4,9,8,15,3,0,11,1,2,12,5,10,14,7, 1,10,13,0,6,9,8,7,4,15,14,3,11,5,2,12 },
	{ 7,13,14,3,0,6,9,10,1,2,8,5,11,12,4,15, 13,8,11,5,6,15,0,3,4,7,2,12,1,10,14,9,
	  10,6,9,0,12,11,7,13,15,1,3,14,5,2,8,4, 3,15,0,6,10,1,13,8,9,4,5,11,12,7,2,14 },
	{ 2,12,4,1,7,10,11,6,8,5,3,15,13,0,14,9, 14,11,2,12,4,7,13,1,5,0,15,10,3,9,8,6,
	  4,2,1,11,10,13,7,8,15,9,12,5,6,3,0,14, 11,8,12,7,1,14,2,13,6,15,0,9,10,4,5,3 },
	{ 12,1,10,15,9,2,6,8,0,13,3,4,14,7,5,11, 10,15,4,2,7,12,9,5,6,1,13,14,0,11,3,8,
	  9,14,15,5,2,8,12,3,7,0,4,10,1,13,11,6, 4,3,2,12,9,5,15,10,11,14,1,7,6,0,8,13 },
	{ 4,11,2,14,15,0,8,13,3,12,9,7,5,10,6,1, 13,0,11,7,4,9,1,10,14,3,5,12,2,15,8,6,
	  1,4,11,13,12,3,7,14,10,15,6,8,0,5,9,2, 6,11,13,8,1,4,10,7,9,5,0,15,14,2,3,12 },
	{ 13,2,8,4,6,15,11,1,10,9,3,14,5,0,12,7, 1,15,13,8,10,3,7,4,12,5,6,11,0,14,9,2,
	  7,11,4,1,9,12,14,2,0,6,10,13,15,3,5,8, 2,1,14,7,4,10,8,13,15,12,9,0,3,5,6,11 } };
static const uint8_t P[32] = { 16,7,20,21,29,12,28,17,1,15,23,26,5,18,31,10,2,8,24,14,32,27,3,9,19,13,30,6,22,11,4,25 };

typedef struct
{
	uint8_t KS[16][48];
	uint8_t E[48];
} Des;

static void des_setkey(Des* d, const uint8_t* key)
{
	uint8_t C[28], D[28];
	for (int i = 0; i < 28; i++) { C[i] = key[PC1_C[i] - 1]; D[i] = key[PC1_D[i] - 1]; }
	for (int i = 0; i < 16; i++)
	{
		for (int k = 0; k < SHIFTS[i]; k++)
		{
			uint8_t c0 = C[0], d0 = D[0];
			memmove(C, C + 1, 27); C[27] = c0;
			memmove(D, D + 1, 27); D[27] = d0;
		}
		for (int j = 0; j < 24; j++)
		{
			d->KS[i][j] = C[PC2_C[j] - 1];
			d->KS[i][j + 24] = D[PC2_D[j] - 28 - 1];
		}
	}
	memcpy(d->E, E0, 48);
}

static void des_encrypt(const Des* d, uint8_t* block)
{
	uint8_t LR[64], tempL[32], preS[48], f[32];
	uint8_t *L = LR, *R = LR + 32;
	for (int j = 0; j < 64; j++) LR[j] = block[IP[j] - 1];
	for (int i = 0; i < 16; i++)
	{
		memcpy(tempL, R, 32);
		for (int j = 0; j < 48; j++) preS[j] = R[d->E[j] - 1] ^ d->KS[i][j];
		for (int j = 0; j < 8; j++)
		{
			const uint8_t* b = preS + 6 * j;
			int k = S[j][(b[0] << 5) | (b[1] << 3) | (b[2] << 2) | (b[3] << 1) | b[4] | (b[5] << 4)];
			f[4 * j] = (k >> 3) & 1; f[4 * j + 1] = (k >> 2) & 1; f[4 * j + 2] = (k >> 1) & 1; f[4 * j + 3] = k & 1;
		}
		for (int j = 0; j < 32; j++) R[j] = L[j] ^ f[P[j] - 1];
		memcpy(L, tempL, 32);
	}
	for (int j = 0; j < 32; j++) { uint8_t t = L[j]; L[j] = R[j]; R[j] = t; }
	for (int j = 0; j < 64; j++) block[j] = LR[FP[j] - 1];
}

/* out gets 13 characters and a terminator. salt needs at least 2 characters (the caller checks). */
void rgss_crypt(const char* pw, size_t pwlen, const char* salt, char out[14])
{
	Des d;
	uint8_t block[66];
	memset(block, 0, sizeof(block));
	for (size_t n = 0, i = 0; n < pwlen && pw[n] && i < 64; n++, i++)
	{
		int c = (uint8_t)pw[n];
		for (int j = 0; j < 7; j++, i++) block[i] = (c >> (6 - j)) & 1;
	}
	des_setkey(&d, block);
	memset(block, 0, sizeof(block));
	for (int i = 0; i < 2; i++)
	{
		int c = (uint8_t)salt[i];
		out[i] = (char)c;
		if (c > 'Z') c -= 6;
		if (c > '9') c -= 7;
		c -= '.';
		for (int j = 0; j < 6; j++)
			if ((c >> j) & 1)
			{
				uint8_t t = d.E[6 * i + j];
				d.E[6 * i + j] = d.E[6 * i + j + 24];
				d.E[6 * i + j + 24] = t;
			}
	}
	for (int i = 0; i < 25; i++) des_encrypt(&d, block);
	for (int i = 0; i < 11; i++)
	{
		int c = 0;
		for (int j = 0; j < 6; j++) c = (c << 1) | block[6 * i + j];
		c += '.';
		if (c > '9') c += 7;
		if (c > 'Z') c += 6;
		out[i + 2] = (char)c;
	}
	out[13] = 0;
}

#ifdef HAVE_MRUBY
#include <mruby.h>
#include <mruby/string.h>

static mrb_value s_crypt(mrb_state* mrb, mrb_value self)
{
	mrb_value salt;
	mrb_get_args(mrb, "S", &salt);
	if (RSTRING_LEN(salt) < 2) mrb_raise(mrb, E_ARGUMENT_ERROR, "salt too short (need >=2 bytes)");
	char out[14];
	rgss_crypt(RSTRING_PTR(self), (size_t)RSTRING_LEN(self), RSTRING_PTR(salt), out);
	return mrb_str_new(mrb, out, 13);
}

void rgss_init_crypt(mrb_state* mrb)
{
	mrb_define_method(mrb, mrb->string_class, "crypt", s_crypt, MRB_ARGS_REQ(1));
}
#endif
