// v9 path, step 4: cache tiers.
// Derived from step 3 (v9path3Mod30Bytes.c). Sieving primes split into two tiers:
//   - Small primes (below SMALL_LIMIT) hit each segment thousands of times. They cross one
//     L1-sized chunk at a time, right after the chunk gets its word patterns, so their marks stay
//     in L1.
//   - Large primes hit each segment a few times per visit, and their marks land on random cache
//     lines. They cross the whole segment at once with a simple table loop. They step through
//     multiples p*k with k coprime to 30030, which skips multiples of 7, 11 and 13 as v9's wheel
//     did, so there are about 28% fewer marks than with the mod-30 wheel.
// The segment grows to 512 KiB, so there are fewer large-prime visits.
// Step 3 notes on the layout:
//   - Byte i covers the 30 numbers [30i, 30i + 30). Bit t is the number 30i + R[t]. Only numbers
//     coprime to 30 get a bit, so 3 and 5 need no marking at all.
//   - A prime p = 30q + c crosses off p*k for k coprime to 30. One wheel cycle of 8 marks moves
//     exactly p bytes, and each mark has a fixed byte offset (q * R[t] + c * R[t] / 30) and a fixed
//     bit for its class c. The compiler gets those as constants, so a mark is one byte OR.
#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

__extension__ typedef unsigned __int128 u128;

#define SEG_WORDS     65536u // Segment size: 512 KiB, 15,728,640 numbers.
#define CHUNK_WORDS   4096u  // L1 chunk: 32 KiB.
#define SMALL_LIMIT   4096u  // Primes below this cross chunk by chunk.
#define PATTERN_LIMIT 127u   // Primes 7..127 use word patterns.
#define K_WHEEL       30030u // Large primes cross p*k for k coprime to this.

// k must stay coprime to 30, and k_index is uint16_t, so only these wheels fit.
static_assert(K_WHEEL == 30 || K_WHEEL == 210 || K_WHEEL == 2310 || K_WHEEL == 30030);

// The 8 residues coprime to 30. Bit t of a byte is residue R[t].
static const uint32_t R[8] = {1, 7, 11, 13, 17, 19, 23, 29};

static int residue_index(uint32_t x) {
  for (int t = 0; t < 8; t++)
    if (R[t] == x)
      return t;
  return -1;
}

// Constant-expression versions of R[] and residue_index() for the unrolled crossing code.
#define RV(t)                                                                                      \
  ((t) == 0   ? 1                                                                                  \
   : (t) == 1 ? 7                                                                                  \
   : (t) == 2 ? 11                                                                                 \
   : (t) == 3 ? 13                                                                                 \
   : (t) == 4 ? 17                                                                                 \
   : (t) == 5 ? 19                                                                                 \
   : (t) == 6 ? 23                                                                                 \
              : 29)
#define IDX(x)                                                                                     \
  ((x) == 1    ? 0                                                                                 \
   : (x) == 7  ? 1                                                                                 \
   : (x) == 11 ? 2                                                                                 \
   : (x) == 13 ? 3                                                                                 \
   : (x) == 17 ? 4                                                                                 \
   : (x) == 19 ? 5                                                                                 \
   : (x) == 23 ? 6                                                                                 \
               : 7)
// Byte offset of mark t inside one wheel cycle, and its bit, for class c = p % 30 and q = p / 30.
#define OFS(c, t) (q * RV(t) + (c) * RV(t) / 30)
#define BIT(c, t) ((uint8_t)(1u << IDX((c) * RV(t) % 30)))

// Checked mark: when it leaves the segment, save the cursor and phase, then return.
#define CHECKED_MARK(c, t)                                                                         \
  o = B + OFS(c, t);                                                                               \
  if (o >= lim) {                                                                                  \
    *cursor = o;                                                                                   \
    *phase  = t;                                                                                   \
    return;                                                                                        \
  }                                                                                                \
  s[o] |= BIT(c, t);

// One crossing function per class. B is the byte where the current wheel cycle starts.
// The switch enters the cycle at the saved phase. The fast loop runs full cycles with no checks.
// The last loop finishes the segment with checks.
#define DEFINE_CROSS(c)                                                                            \
  static void cross_##c(uint8_t *s, uint64_t q, uint64_t *cursor, uint8_t *phase, uint64_t lim) { \
    const uint64_t p = 30 * q + (c);                                                               \
    uint64_t       B = *cursor - (q * R[*phase] + (c) * R[*phase] / 30);                           \
    uint64_t       o;                                                                              \
    switch (*phase) {                                                                              \
    case 0: CHECKED_MARK(c, 0) [[fallthrough]];                                                   \
    case 1: CHECKED_MARK(c, 1) [[fallthrough]];                                                   \
    case 2: CHECKED_MARK(c, 2) [[fallthrough]];                                                   \
    case 3: CHECKED_MARK(c, 3) [[fallthrough]];                                                   \
    case 4: CHECKED_MARK(c, 4) [[fallthrough]];                                                   \
    case 5: CHECKED_MARK(c, 5) [[fallthrough]];                                                   \
    case 6: CHECKED_MARK(c, 6) [[fallthrough]];                                                   \
    case 7: CHECKED_MARK(c, 7)                                                                     \
    }                                                                                              \
    B += p;                                                                                        \
    while (B + OFS(c, 7) < lim) {                                                                  \
      s[B + OFS(c, 0)] |= BIT(c, 0);                                                               \
      s[B + OFS(c, 1)] |= BIT(c, 1);                                                               \
      s[B + OFS(c, 2)] |= BIT(c, 2);                                                               \
      s[B + OFS(c, 3)] |= BIT(c, 3);                                                               \
      s[B + OFS(c, 4)] |= BIT(c, 4);                                                               \
      s[B + OFS(c, 5)] |= BIT(c, 5);                                                               \
      s[B + OFS(c, 6)] |= BIT(c, 6);                                                               \
      s[B + OFS(c, 7)] |= BIT(c, 7);                                                               \
      B += p;                                                                                      \
    }                                                                                              \
    for (;;) {                                                                                     \
      CHECKED_MARK(c, 0)                                                                           \
      CHECKED_MARK(c, 1)                                                                           \
      CHECKED_MARK(c, 2)                                                                           \
      CHECKED_MARK(c, 3)                                                                           \
      CHECKED_MARK(c, 4)                                                                           \
      CHECKED_MARK(c, 5)                                                                           \
      CHECKED_MARK(c, 6)                                                                           \
      CHECKED_MARK(c, 7)                                                                           \
      B += p;                                                                                      \
    }                                                                                              \
  }

DEFINE_CROSS(1)
DEFINE_CROSS(7)
DEFINE_CROSS(11)
DEFINE_CROSS(13)
DEFINE_CROSS(17)
DEFINE_CROSS(19)
DEFINE_CROSS(23)
DEFINE_CROSS(29)

// Rolling state for one sieving prime.
typedef struct {
  uint32_t q;      // p / 30
  uint8_t  cls;    // residue_index(p % 30)
  uint8_t  phase;  // residue_index(k % 30) for the next multiple p * k
  uint16_t kphase; // large primes only: index of k in the K_WHEEL residues
  uint64_t cursor; // absolute byte of the next multiple
} Crosser;

// Crosses one prime over segment bytes [0, lim). segbyte is the segment's first absolute byte.
static void cross(uint8_t *s, Crosser *c, uint64_t segbyte, uint64_t lim) {
  uint64_t b = c->cursor - segbyte;
  switch (c->cls) {
  case 0: cross_1(s, c->q, &b, &c->phase, lim); break;
  case 1: cross_7(s, c->q, &b, &c->phase, lim); break;
  case 2: cross_11(s, c->q, &b, &c->phase, lim); break;
  case 3: cross_13(s, c->q, &b, &c->phase, lim); break;
  case 4: cross_17(s, c->q, &b, &c->phase, lim); break;
  case 5: cross_19(s, c->q, &b, &c->phase, lim); break;
  case 6: cross_23(s, c->q, &b, &c->phase, lim); break;
  case 7: cross_29(s, c->q, &b, &c->phase, lim); break;
  }
  c->cursor = b + segbyte;
}

// K_WHEEL tables. Residue t of k (coprime to K_WHEEL) steps to residue t + 1 by k_gap[t]. For a
// prime p = 30q + c, that moves the mark q * k_gap[t] + k_byte[cls][t] bytes, and the mark at
// residue t uses bit k_bit[cls][t].
static uint32_t k_count;
static uint16_t k_index[K_WHEEL];
static uint8_t  k_gap[K_WHEEL], k_byte[8][K_WHEEL], k_bit[8][K_WHEEL];

static void build_k_wheel(void) {
  uint32_t residues[K_WHEEL];
  for (uint32_t k = 1; k <= K_WHEEL; k++)
    if (k % 2 && k % 3 && k % 5 && (K_WHEEL % 7 || k % 7) && (K_WHEEL % 11 || k % 11) &&
        (K_WHEEL % 13 || k % 13)) {
      k_index[k % K_WHEEL] = (uint16_t)k_count;
      residues[k_count++]  = k;
    }
  for (uint32_t t = 0; t < k_count; t++) {
    uint32_t k = residues[t];
    uint32_t d = (t + 1 < k_count ? residues[t + 1] : residues[0] + K_WHEEL) - k;
    k_gap[t]   = (uint8_t)d;
    for (int cls = 0; cls < 8; cls++) {
      uint32_t c     = R[cls];
      k_byte[cls][t] = (uint8_t)(c * (k + d) / 30 - c * k / 30);
      k_bit[cls][t]  = (uint8_t)(1u << residue_index(c * k % 30));
    }
  }
}

// Crosses one large prime over segment bytes [0, lim), one table step per mark.
static void cross_large(uint8_t *s, Crosser *c, uint64_t segbyte, uint64_t lim) {
  uint64_t       o     = c->cursor - segbyte;
  uint32_t       t     = c->kphase;
  const uint64_t q     = c->q;
  const uint8_t *bytes = k_byte[c->cls], *bits = k_bit[c->cls];
  while (o < lim) {
    s[o] |= bits[t];
    o += q * k_gap[t] + bytes[t];
    if (++t == k_count)
      t = 0;
  }
  c->cursor = o + segbyte;
  c->kphase = (uint16_t)t;
}

static uint64_t isqrt64(uint64_t n) {
  uint64_t r = 0;
  for (uint64_t b = 1ULL << 31; b; b >>= 1)
    if ((r + b) <= n / (r + b))
      r += b;
  return r;
}

static void print_u128(FILE *f, u128 v) {
  char   buffer[40];
  size_t n = 0;
  do {
    buffer[n++] = (char)('0' + (v % 10));
    v /= 10;
  } while (v > 0);
  while (n > 0)
    fputc(buffer[--n], f);
}

// Parses and validates the endpoint argument.
static int parse_args(const char *text, uint64_t *end) {
  char *endptr;
  errno = 0;
  *end  = strtoull(text, &endptr, 10);
  if (endptr == text || *endptr != '\0' || *end < 2) {
    printf("Invalid endpoint: %s\n", text);
    return -1;
  }
  // The last segment computes numbers up to end + 30 * 8 * SEG_WORDS, which must fit in 64 bits.
  if (errno == ERANGE || *end > UINT64_MAX - 30ULL * 8 * SEG_WORDS) {
    printf("Endpoint too large, use a smaller number. Exiting...\n");
    return -1;
  }
  return 0;
}

// Byte sieve of 2..limit. Returns the primes and their count.
static uint32_t *base_prime_sieve(uint64_t limit, uint32_t *count) {
  unsigned char *is_composite = calloc(limit + 1, 1);
  uint32_t      *primes       = malloc((limit / 2 + 2) * sizeof *primes);
  if (is_composite == NULL || primes == NULL) {
    free(is_composite);
    free(primes);
    return NULL;
  }
  uint32_t n = 0;
  for (uint64_t p = 2; p <= limit; p++) {
    if (is_composite[p])
      continue;
    primes[n++] = (uint32_t)p;
    for (uint64_t j = p * p; j <= limit; j += p)
      is_composite[j] = 1;
  }
  free(is_composite);
  *count = n;
  return primes;
}

int main(int argc, char *argv[]) {
  const char *endpoint_arg = NULL;
  _Bool       sum_only     = 0;
  uint64_t    end          = 1ULL << 31;

  if (argc > 3) {
    printf("Usage: %s <endpoint> [--sum-only]\n", argv[0]);
    return EXIT_FAILURE;
  }
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--sum-only") == 0) {
      sum_only = 1;
    } else if (endpoint_arg == NULL) {
      endpoint_arg = argv[i];
    } else {
      printf("Unknown argument: %s\n", argv[i]);
      return EXIT_FAILURE;
    }
  }
  if (endpoint_arg != NULL && parse_args(endpoint_arg, &end) != 0)
    return EXIT_FAILURE;

  // 2, 3 and 5 have no bits in the mod-30 layout.
  u128     prime_sum   = 0;
  uint64_t prime_count = 0;
  for (uint64_t p = 2; p <= 5 && p <= end; p++)
    if (p != 4) {
      prime_sum += p;
      prime_count++;
    }

  uint64_t  root      = isqrt64(end);
  uint32_t  npr       = 0;
  uint32_t *primes    = base_prime_sieve(root > PATTERN_LIMIT ? root : PATTERN_LIMIT, &npr);
  uint64_t *segment   = malloc(SEG_WORDS * sizeof(uint64_t));
  Crosser  *crossers  = malloc((npr + 1) * sizeof(Crosser));
  uint64_t *pattern[PATTERN_LIMIT / 2 + 1]; // At most PATTERN_LIMIT / 2 + 1 primes fit below it.
  uint32_t  pattern_p[PATTERN_LIMIT / 2 + 1];
  uint32_t  npattern  = 0;
  if (primes == NULL || segment == NULL || crossers == NULL) {
    printf("Unable to allocate sieve memory. Exiting...\n");
    return EXIT_FAILURE;
  }

  // Word patterns for 7 <= p <= PATTERN_LIMIT. A word covers 240 numbers, so the multiples of p
  // repeat every p words.
  uint32_t first = 0;
  for (; first < npr && primes[first] <= PATTERN_LIMIT; first++) {
    uint64_t p = primes[first];
    if (p < 7)
      continue;
    uint64_t *words = calloc(p, sizeof(uint64_t));
    if (words == NULL) {
      printf("Unable to allocate word patterns. Exiting...\n");
      return EXIT_FAILURE;
    }
    for (uint64_t n = p; n < 240 * p; n += 2 * p) {
      int t = residue_index((uint32_t)(n % 30));
      if (t >= 0)
        words[n / 240] |= 1ULL << ((n / 30 % 8) * 8 + (uint64_t)t);
    }
    pattern_p[npattern] = (uint32_t)p;
    pattern[npattern++] = words;
  }

  // The K_WHEEL tables take about a millisecond to build. Small endpoints have no large primes.
  if (root >= SMALL_LIMIT)
    build_k_wheel();

  // Crossing primes: PATTERN_LIMIT < p <= root. Each starts at p * p, so k = p.
  uint32_t ncross = 0;
  for (uint32_t i = first; i < npr && primes[i] <= root; i++) {
    uint64_t p         = primes[i];
    crossers[ncross++] = (Crosser){.q      = (uint32_t)(p / 30),
                                   .cls    = (uint8_t)residue_index((uint32_t)(p % 30)),
                                   .phase  = (uint8_t)residue_index((uint32_t)(p % 30)),
                                   .kphase = p >= SMALL_LIMIT ? k_index[p % K_WHEEL] : 0,
                                   .cursor = p * p / 30};
  }

  // Masks for summation. Byte b of a word adds 30 * b. Bit t adds R[t] = 1 + 2 * code[t], where
  // code = {0, 3, 5, 6, 8, 9, 11, 14}. RES_k holds the bits whose code has binary digit k set.
  const uint64_t BYTE_1 = 0xFF00FF00FF00FF00ULL, BYTE_2 = 0xFFFF0000FFFF0000ULL,
                 BYTE_4 = 0xFFFFFFFF00000000ULL;
  const uint64_t RES_1 = 0x6666666666666666ULL, RES_2 = 0xCACACACACACACACAULL,
                 RES_4 = 0x8C8C8C8C8C8C8C8CULL, RES_8 = 0xF0F0F0F0F0F0F0F0ULL;

  uint64_t total_words = (end / 30 + 1 + 7) / 8; // Words covering the bytes for 0..end.
  uint32_t active      = 0;
  uint8_t *s           = (uint8_t *)segment;

  for (uint64_t w0 = 0; w0 < total_words; w0 += SEG_WORDS) {
    uint64_t nw      = total_words - w0 < SEG_WORDS ? total_words - w0 : SEG_WORDS;
    uint64_t segbyte = w0 * 8;
    uint64_t lim     = nw * 8;
    uint64_t high    = 30 * (segbyte + lim); // First number past this segment.

    while (active < ncross && (uint64_t)primes[first + active] * primes[first + active] < high)
      active++;
    uint32_t nsmall = 0;
    while (nsmall < active && primes[first + nsmall] < SMALL_LIMIT)
      nsmall++;

    // Tier 1, per L1 chunk: word patterns, then the small primes.
    for (uint64_t c0 = 0; c0 < nw; c0 += CHUNK_WORDS) {
      uint64_t c1 = c0 + CHUNK_WORDS < nw ? c0 + CHUNK_WORDS : nw;
      if (npattern == 0)
        memset(segment + c0, 0, (c1 - c0) * 8);
      for (uint32_t k = 0; k < npattern; k++) {
        uint64_t        p     = pattern_p[k];
        const uint64_t *words = pattern[k];
        uint64_t        r     = (w0 + c0) % p;
        for (uint64_t i = c0; i < c1;) {
          uint64_t run = p - r;
          if (run > c1 - i)
            run = c1 - i;
          if (k == 0)
            memcpy(segment + i, words + r, run * 8);
          else
            for (uint64_t t = 0; t < run; t++)
              segment[i + t] |= words[r + t];
          i += run;
          r = 0;
        }
      }
      if (w0 == 0 && c0 == 0) {
        s[0] |= 1; // 1 is not prime.
        for (uint32_t k = 0; k < npattern; k++) // The patterns marked the pattern primes too.
          s[pattern_p[k] / 30] &= (uint8_t)~(1u << residue_index(pattern_p[k] % 30));
      }
      for (uint32_t i = 0; i < nsmall; i++)
        cross(s, &crossers[i], segbyte, c1 * 8);
    }

    // Tier 2, whole segment: the large primes.
    for (uint32_t i = nsmall; i < active; i++)
      cross_large(s, &crossers[i], segbyte, lim);

    // Mark numbers above end in the final word as composite.
    if (w0 + nw == total_words) {
      uint64_t last = nw - 1, mask = 0;
      for (uint64_t b = 0; b < 64; b++)
        if (30 * (segbyte + last * 8 + b / 8) + R[b % 8] > end)
          mask |= 1ULL << b;
      segment[last] |= mask;
    }

    uint64_t count = 0, byte_sum = 0, code_sum = 0;
    for (uint64_t i = 0; i < nw; i++) {
      uint64_t w = ~segment[i];
      uint64_t c = (uint64_t)__builtin_popcountll(w);
      count += c;
      byte_sum += 8 * i * c + (uint64_t)__builtin_popcountll(w & BYTE_1) +
                  2 * (uint64_t)__builtin_popcountll(w & BYTE_2) +
                  4 * (uint64_t)__builtin_popcountll(w & BYTE_4);
      code_sum += (uint64_t)__builtin_popcountll(w & RES_1) +
                  2 * (uint64_t)__builtin_popcountll(w & RES_2) +
                  4 * (uint64_t)__builtin_popcountll(w & RES_4) +
                  8 * (uint64_t)__builtin_popcountll(w & RES_8);
    }
    // Each prime is 30 * (segbyte + local byte) + 1 + 2 * code.
    prime_sum += (u128)30 * segbyte * count + (u128)30 * byte_sum + count + 2 * (u128)code_sum;
    prime_count += count;

    if (!sum_only && isatty(STDERR_FILENO) && (w0 / SEG_WORDS) % 64 == 0) {
      fprintf(stderr, "\rCompletion %%: %5.2f", 100.0 * (double)(w0 + nw) / (double)total_words);
      fflush(stderr);
    }
  }

  if (!sum_only) {
    if (isatty(STDERR_FILENO))
      fprintf(stderr, "\rCompletion %%: %5.2f\n", 100.0);
    printf("Found %lu primes [0, %lu]\n", prime_count, end);
    fputs("Sum of found primes is ", stdout);
  }
  print_u128(stdout, prime_sum);
  putchar('\n');

  for (uint32_t k = 0; k < npattern; k++)
    free(pattern[k]);
  free(crossers);
  free(segment);
  free(primes);
  return EXIT_SUCCESS;
}
