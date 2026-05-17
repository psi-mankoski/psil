/*
    File:   Bignum.cpp
    Author: ***PSI***  (initial bignum support)
    Date:   2026-05-17

    Description:
       Arbitrary-precision integer support for Psil.

       Two backends are selectable at compile time:

         * Default (no flag):  hand-rolled, using little-endian base-10^9
           limbs.  Keeps Psil dependency-free.
         * -DBIGNUM_USES_GMP:  wraps libgmp's mpz_t.

       Both backends present the same Form-level API declared in Psil.h:

           MakeBignumFromInt, MakeBignumFromString,
           IsBignum, IsExactInteger, NormalizeBignum,
           BignumCompare, BignumPrint, BignumPlus, BignumMinus,
           BignumNegate, BignumTimes, BignumDivide, BignumRemainder,
           BignumAdd1, BignumSub1.

       Mixed integer/bignum operands are accepted; small-integer args are
       promoted to bignum as needed.  Results are run through
       NormalizeBignum so that a value that fits in a PsilInteger comes
       back as kPsilInteger rather than a one-limb bignum.

    Copyright (c) 2026 Joseph J. Mankoski ***PSI***
*/


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include "Psil.h"


/* ---------------------------------------------------------------------- */
/* Form allocation helper (defined in Primitives.cpp).                    */
/* ---------------------------------------------------------------------- */

extern Form *AllocateForm(void);


/* ---------------------------------------------------------------------- */
/* Backend selection.                                                     */
/* ---------------------------------------------------------------------- */

#ifdef BIGNUM_USES_GMP

// ====================================================================
// GMP backend.
// ====================================================================

static PsilBignum *NewBignum(void)
{
    PsilBignum *b = (PsilBignum *) malloc(sizeof(PsilBignum));
    if (!b) {
        Error("NewBignum():  malloc failed!\n");
        return NULL;
    }
    mpz_init(b->value);
    return b;
}

static PsilBignum *BignumFromInt(int n)
{
    PsilBignum *b = NewBignum();
    if (b)
      mpz_set_si(b->value, n);
    return b;
}

static PsilBignum *BignumFromCString(const char *s)
{
    PsilBignum *b = NewBignum();
    if (b && mpz_set_str(b->value, s, 10) != 0) {
        mpz_clear(b->value);
        free(b);
        return NULL;
    }
    return b;
}

static bool BignumFitsInInt(const PsilBignum *b, int *out)
{
    if (mpz_fits_sint_p(b->value)) {
        if (out)
          *out = (int) mpz_get_si(b->value);
        return true;
    }
    return false;
}

static int BignumCmpRaw(const PsilBignum *a, const PsilBignum *b)
{
    int c = mpz_cmp(a->value, b->value);
    return (c > 0) ? 1 : (c < 0 ? -1 : 0);
}

static int BignumPrintRaw(const PsilBignum *b, FILE *out)
{
    gmp_fprintf(out, "%Zd", b->value);
    return kPsilOK;
}

static PsilBignum *BignumAddRaw(const PsilBignum *a, const PsilBignum *b)
{
    PsilBignum *r = NewBignum();
    if (r) mpz_add(r->value, a->value, b->value);
    return r;
}

static PsilBignum *BignumSubRaw(const PsilBignum *a, const PsilBignum *b)
{
    PsilBignum *r = NewBignum();
    if (r) mpz_sub(r->value, a->value, b->value);
    return r;
}

static PsilBignum *BignumNegRaw(const PsilBignum *a)
{
    PsilBignum *r = NewBignum();
    if (r) mpz_neg(r->value, a->value);
    return r;
}

static PsilBignum *BignumMulRaw(const PsilBignum *a, const PsilBignum *b)
{
    PsilBignum *r = NewBignum();
    if (r) mpz_mul(r->value, a->value, b->value);
    return r;
}

// Truncated division:  quotient rounds toward zero.
static PsilBignum *BignumDivModRaw(const PsilBignum *a, const PsilBignum *b,
                                   PsilBignum **r_out)
{
    PsilBignum *q = NewBignum();
    PsilBignum *r = NewBignum();
    if (q && r)
      mpz_tdiv_qr(q->value, r->value, a->value, b->value);
    if (r_out) *r_out = r;
    return q;
}

static bool BignumIsZero(const PsilBignum *b)
{
    return mpz_sgn(b->value) == 0;
}

#else  // !BIGNUM_USES_GMP

// ====================================================================
// Hand-rolled backend:  base-10^9 little-endian limbs.
// Decimal base makes I/O trivial; uint64_t intermediates keep arithmetic
// simple at the cost of speed -- this is a pedagogical implementation.
// ====================================================================

#include <stdint.h>

static const uint32_t kBnBase   = 1000000000U;   // 10^9
static const int      kBnDigits = 9;             // decimal digits per limb

static PsilBignum *AllocBignum(uint32_t cap)
{
    PsilBignum *b = (PsilBignum *) malloc(sizeof(PsilBignum));
    if (!b) {
        Error("AllocBignum():  malloc failed!\n");
        return NULL;
    }
    b->sign = 0;
    b->nlimbs = 0;
    b->cap = cap ? cap : 1;
    b->limbs = (PsilBignumLimb *) calloc(b->cap, sizeof(PsilBignumLimb));
    if (!b->limbs) {
        free(b);
        Error("AllocBignum():  calloc failed!\n");
        return NULL;
    }
    return b;
}

static void TrimLeadingZeros(PsilBignum *b)
{
    while (b->nlimbs > 0 && b->limbs[b->nlimbs - 1] == 0)
      b->nlimbs--;
    if (b->nlimbs == 0)
      b->sign = 0;
}

static PsilBignum *BignumFromInt(int n)
{
    PsilBignum *b = AllocBignum(3);   // INT_MIN needs at most 2 base-10^9 limbs
    if (!b) return NULL;
    if (n == 0)
      return b;
    int64_t v = (int64_t) n;
    if (v < 0) { b->sign = -1; v = -v; } else { b->sign = 1; }
    uint32_t i = 0;
    while (v > 0 && i < b->cap) {
        b->limbs[i++] = (PsilBignumLimb)(v % kBnBase);
        v /= kBnBase;
    }
    b->nlimbs = i;
    return b;
}

// Magnitude comparison only (signs ignored).
static int CmpAbs(const PsilBignum *a, const PsilBignum *b)
{
    if (a->nlimbs != b->nlimbs)
      return a->nlimbs < b->nlimbs ? -1 : 1;
    for (uint32_t i = a->nlimbs; i > 0; i--) {
        if (a->limbs[i - 1] != b->limbs[i - 1])
          return a->limbs[i - 1] < b->limbs[i - 1] ? -1 : 1;
    }
    return 0;
}

// Set *out to |a| + |b|.
static PsilBignum *AddAbs(const PsilBignum *a, const PsilBignum *b)
{
    uint32_t na = a->nlimbs, nb = b->nlimbs;
    uint32_t n = (na > nb ? na : nb) + 1;
    PsilBignum *r = AllocBignum(n);
    if (!r) return NULL;

    uint64_t carry = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t sum = carry;
        if (i < na) sum += a->limbs[i];
        if (i < nb) sum += b->limbs[i];
        r->limbs[i] = (PsilBignumLimb)(sum % kBnBase);
        carry = sum / kBnBase;
    }
    r->nlimbs = n;
    TrimLeadingZeros(r);
    return r;
}

// Set *out to |a| - |b|.  Precondition:  |a| >= |b|.
static PsilBignum *SubAbs(const PsilBignum *a, const PsilBignum *b)
{
    PsilBignum *r = AllocBignum(a->nlimbs);
    if (!r) return NULL;

    int64_t borrow = 0;
    for (uint32_t i = 0; i < a->nlimbs; i++) {
        int64_t diff = (int64_t) a->limbs[i] - borrow;
        if (i < b->nlimbs) diff -= b->limbs[i];
        if (diff < 0) { diff += kBnBase; borrow = 1; }
        else          { borrow = 0; }
        r->limbs[i] = (PsilBignumLimb) diff;
    }
    r->nlimbs = a->nlimbs;
    TrimLeadingZeros(r);
    return r;
}

static PsilBignum *BignumAddRaw(const PsilBignum *a, const PsilBignum *b)
{
    if (a->sign == 0) {
        PsilBignum *r = AllocBignum(b->nlimbs ? b->nlimbs : 1);
        if (!r) return NULL;
        r->sign = b->sign;
        r->nlimbs = b->nlimbs;
        for (uint32_t i = 0; i < b->nlimbs; i++) r->limbs[i] = b->limbs[i];
        return r;
    }
    if (b->sign == 0) {
        PsilBignum *r = AllocBignum(a->nlimbs ? a->nlimbs : 1);
        if (!r) return NULL;
        r->sign = a->sign;
        r->nlimbs = a->nlimbs;
        for (uint32_t i = 0; i < a->nlimbs; i++) r->limbs[i] = a->limbs[i];
        return r;
    }
    if (a->sign == b->sign) {
        PsilBignum *r = AddAbs(a, b);
        if (r) r->sign = (r->nlimbs == 0) ? 0 : a->sign;
        return r;
    }
    // Different signs:  subtract the smaller magnitude from the larger.
    int c = CmpAbs(a, b);
    if (c == 0)
      return AllocBignum(1);                                  // zero
    if (c > 0) {
        PsilBignum *r = SubAbs(a, b);
        if (r) r->sign = (r->nlimbs == 0) ? 0 : a->sign;
        return r;
    } else {
        PsilBignum *r = SubAbs(b, a);
        if (r) r->sign = (r->nlimbs == 0) ? 0 : b->sign;
        return r;
    }
}

static PsilBignum *BignumNegRaw(const PsilBignum *a)
{
    PsilBignum *r = AllocBignum(a->nlimbs ? a->nlimbs : 1);
    if (!r) return NULL;
    r->sign = -a->sign;
    r->nlimbs = a->nlimbs;
    for (uint32_t i = 0; i < a->nlimbs; i++) r->limbs[i] = a->limbs[i];
    return r;
}

static PsilBignum *BignumSubRaw(const PsilBignum *a, const PsilBignum *b)
{
    PsilBignum negB;
    PsilBignumLimb localLimbs[64];
    PsilBignum tmp;
    (void) localLimbs;  (void) tmp;
    // Construct -b on a temporary by cloning into a fresh struct.
    negB.sign   = -b->sign;
    negB.nlimbs = b->nlimbs;
    negB.cap    = b->nlimbs ? b->nlimbs : 1;
    negB.limbs  = b->limbs;   // const-cast away; AddRaw only reads.
    return BignumAddRaw(a, &negB);
}

static PsilBignum *BignumMulRaw(const PsilBignum *a, const PsilBignum *b)
{
    if (a->sign == 0 || b->sign == 0)
      return AllocBignum(1);   // zero

    uint32_t n = a->nlimbs + b->nlimbs;
    PsilBignum *r = AllocBignum(n);
    if (!r) return NULL;

    for (uint32_t i = 0; i < a->nlimbs; i++) {
        uint64_t carry = 0;
        for (uint32_t j = 0; j < b->nlimbs; j++) {
            uint64_t cur = (uint64_t) r->limbs[i + j]
                         + (uint64_t) a->limbs[i] * b->limbs[j]
                         + carry;
            r->limbs[i + j] = (PsilBignumLimb)(cur % kBnBase);
            carry = cur / kBnBase;
        }
        r->limbs[i + b->nlimbs] = (PsilBignumLimb) carry;
    }
    r->nlimbs = n;
    r->sign = a->sign * b->sign;
    TrimLeadingZeros(r);
    return r;
}

// Multiply unsigned magnitude by a base-10^9 limb in place; returns carry.
// Used inside long division to compute "trial * v".
static PsilBignum *MulAbsByLimb(const PsilBignum *a, uint32_t lambda)
{
    if (lambda == 0 || a->nlimbs == 0)
      return AllocBignum(1);
    PsilBignum *r = AllocBignum(a->nlimbs + 1);
    if (!r) return NULL;
    uint64_t carry = 0;
    for (uint32_t i = 0; i < a->nlimbs; i++) {
        uint64_t cur = (uint64_t) a->limbs[i] * lambda + carry;
        r->limbs[i] = (PsilBignumLimb)(cur % kBnBase);
        carry = cur / kBnBase;
    }
    r->limbs[a->nlimbs] = (PsilBignumLimb) carry;
    r->nlimbs = a->nlimbs + 1;
    r->sign = 1;
    TrimLeadingZeros(r);
    return r;
}

// Truncated division on magnitudes:  returns quotient, writes remainder.
// Uses schoolbook long division at the base-10^9 limb level, with an
// estimate-then-correct inner loop (Knuth Algorithm D, simplified).
static PsilBignum *DivModAbs(const PsilBignum *u, const PsilBignum *v,
                             PsilBignum **r_out)
{
    if (v->nlimbs == 0) {                                     // /0 guard
        if (r_out) *r_out = NULL;
        return NULL;
    }
    if (CmpAbs(u, v) < 0) {
        PsilBignum *q = AllocBignum(1);                       // q = 0
        PsilBignum *r = AllocBignum(u->nlimbs ? u->nlimbs : 1);
        if (r) {
            r->sign = u->sign == 0 ? 0 : 1;
            r->nlimbs = u->nlimbs;
            for (uint32_t i = 0; i < u->nlimbs; i++) r->limbs[i] = u->limbs[i];
        }
        if (r_out) *r_out = r;
        return q;
    }

    // Single-limb divisor:  short division.
    if (v->nlimbs == 1) {
        uint32_t d = v->limbs[0];
        PsilBignum *q = AllocBignum(u->nlimbs);
        if (!q) return NULL;
        q->nlimbs = u->nlimbs;
        q->sign = 1;
        uint64_t rem = 0;
        for (uint32_t i = u->nlimbs; i > 0; i--) {
            uint64_t cur = rem * kBnBase + u->limbs[i - 1];
            q->limbs[i - 1] = (PsilBignumLimb)(cur / d);
            rem = cur % d;
        }
        TrimLeadingZeros(q);
        if (r_out) {
            PsilBignum *r = AllocBignum(1);
            if (r) {
                r->limbs[0] = (PsilBignumLimb) rem;
                r->nlimbs = rem ? 1 : 0;
                r->sign   = rem ? 1 : 0;
            }
            *r_out = r;
        }
        return q;
    }

    // Multi-limb divisor:  iterative quotient-digit estimation.
    // r holds the running remainder; it grows as we shift in dividend
    // limbs from the top and shrinks again after each subtraction step.
    PsilBignum *q = AllocBignum(u->nlimbs);
    if (!q) return NULL;
    q->nlimbs = u->nlimbs;
    q->sign = 1;

    PsilBignum *r = AllocBignum(u->nlimbs + 1);
    if (!r) { free(q->limbs); free(q); return NULL; }
    r->nlimbs = 0;
    r->sign = 1;

    for (uint32_t i = u->nlimbs; i > 0; i--) {
        // r = r * B + u[i-1]    (shift left by one limb, add new least-sig)
        for (uint32_t k = r->nlimbs; k > 0; k--)
          r->limbs[k] = r->limbs[k - 1];
        r->limbs[0] = u->limbs[i - 1];
        if (r->nlimbs > 0 || u->limbs[i - 1] != 0)
          r->nlimbs++;
        TrimLeadingZeros(r);

        // Estimate next quotient digit using top two limbs of r and
        // top limb of v.
        uint32_t d = 0;
        if (CmpAbs(r, v) >= 0) {
            uint64_t hi;
            if (r->nlimbs > v->nlimbs)
              hi = (uint64_t) r->limbs[r->nlimbs - 1] * kBnBase
                 + r->limbs[r->nlimbs - 2];
            else
              hi = r->limbs[r->nlimbs - 1];
            uint64_t trial = hi / v->limbs[v->nlimbs - 1];
            if (trial >= kBnBase) trial = kBnBase - 1;

            // Correct the estimate down (rarely more than 2 iterations).
            for (;;) {
                PsilBignum *t = MulAbsByLimb(v, (uint32_t) trial);
                int cmp = CmpAbs(t, r);
                if (cmp <= 0) {
                    PsilBignum *r2 = SubAbs(r, t);
                    free(t->limbs); free(t);
                    free(r->limbs); free(r);
                    r = r2;
                    if (!r) { free(q->limbs); free(q); return NULL; }
                    d = (uint32_t) trial;
                    break;
                }
                free(t->limbs); free(t);
                if (trial == 0) break;
                trial--;
            }
        }
        q->limbs[i - 1] = d;
    }

    TrimLeadingZeros(q);
    if (r->nlimbs == 0) r->sign = 0;
    if (r_out) *r_out = r;
    else      { free(r->limbs); free(r); }
    return q;
}

// Truncated division:  quotient rounds toward zero.  Sign of remainder
// matches sign of dividend (C semantics).
static PsilBignum *BignumDivModRaw(const PsilBignum *a, const PsilBignum *b,
                                   PsilBignum **r_out)
{
    PsilBignum *rmag = NULL;
    PsilBignum *q = DivModAbs(a, b, &rmag);
    if (!q) {
        if (r_out) *r_out = NULL;
        return NULL;
    }
    if (q->nlimbs == 0) q->sign = 0;
    else                q->sign = a->sign * b->sign;
    if (rmag) {
        if (rmag->nlimbs == 0) rmag->sign = 0;
        else                   rmag->sign = a->sign;
    }
    if (r_out) *r_out = rmag;
    else      { if (rmag) { free(rmag->limbs); free(rmag); } }
    return q;
}

static int BignumCmpRaw(const PsilBignum *a, const PsilBignum *b)
{
    if (a->sign != b->sign) return a->sign < b->sign ? -1 : 1;
    if (a->sign == 0) return 0;
    int c = CmpAbs(a, b);
    return a->sign > 0 ? c : -c;
}

static bool BignumFitsInInt(const PsilBignum *b, int *out)
{
    if (b->sign == 0) { if (out) *out = 0; return true; }
    // Max:  INT_MAX = 2147483647 = two base-10^9 limbs (2,147483647).
    // Min:  INT_MIN = -2147483648.
    if (b->nlimbs > 2) return false;
    uint64_t mag = b->limbs[0];
    if (b->nlimbs == 2) mag += (uint64_t) b->limbs[1] * kBnBase;
    if (b->sign > 0) {
        if (mag > (uint64_t) INT_MAX) return false;
        if (out) *out = (int) mag;
    } else {
        if (mag > (uint64_t) INT_MAX + 1ULL) return false;
        if (out) *out = (mag == (uint64_t) INT_MAX + 1ULL)
                          ? INT_MIN : -(int) mag;
    }
    return true;
}

static int BignumPrintRaw(const PsilBignum *b, FILE *out)
{
    if (b->sign == 0) {
        fputc('0', out);
        return kPsilOK;
    }
    if (b->sign < 0) fputc('-', out);
    fprintf(out, "%u", b->limbs[b->nlimbs - 1]);
    for (uint32_t i = b->nlimbs - 1; i > 0; i--)
      fprintf(out, "%09u", b->limbs[i - 1]);
    return kPsilOK;
}

static PsilBignum *BignumFromCString(const char *s)
{
    if (!s || !*s) return NULL;
    const char *p = s;
    int sign = 1;
    if (*p == '+') p++;
    else if (*p == '-') { sign = -1; p++; }
    if (!*p) return NULL;
    const char *digits = p;
    while (*p) {
        if (!isdigit((unsigned char) *p)) return NULL;
        p++;
    }
    size_t ndigits = (size_t)(p - digits);
    if (ndigits == 0) return NULL;
    // Skip leading zeros.
    while (ndigits > 1 && *digits == '0') { digits++; ndigits--; }
    if (ndigits == 1 && *digits == '0') {
        return AllocBignum(1);   // zero
    }
    uint32_t nlimbs = (uint32_t)((ndigits + kBnDigits - 1) / kBnDigits);
    PsilBignum *b = AllocBignum(nlimbs);
    if (!b) return NULL;
    b->sign = sign;
    b->nlimbs = nlimbs;
    // Fill limbs from the right (least-significant first):  take up to
    // kBnDigits decimal digits at a time off the tail of the string.
    size_t remaining = ndigits;
    uint32_t li = 0;
    while (remaining > 0) {
        size_t take = remaining > (size_t) kBnDigits ? (size_t) kBnDigits : remaining;
        char buf[16];
        memcpy(buf, digits + remaining - take, take);
        buf[take] = '\0';
        b->limbs[li++] = (PsilBignumLimb) strtoul(buf, NULL, 10);
        remaining -= take;
    }
    TrimLeadingZeros(b);
    return b;
}

static bool BignumIsZero(const PsilBignum *b)
{
    return b->sign == 0;
}

#endif  // BIGNUM_USES_GMP


/* ---------------------------------------------------------------------- */
/* Form-level wrappers (shared between backends).                         */
/* ---------------------------------------------------------------------- */

static Form *WrapBignum(PsilBignum *b)
{
    if (!b) return ErrorForm("WrapBignum():  null bignum!\n");
    Form *form = AllocateForm();
    if (!form) return ErrorForm("WrapBignum():  AllocateForm() failed!\n");
    form->type = kPsilBignum;
    form->value.bignum = b;
    return form;
}

Form *MakeBignumFromInt(int n)
{
    return WrapBignum(BignumFromInt(n));
}

Form *MakeBignumFromString(const char *digits)
{
    PsilBignum *b = BignumFromCString(digits);
    if (!b) return ErrorForm("MakeBignumFromString():  bad digit string \"%s\"!\n", digits);
    return WrapBignum(b);
}

Form *NormalizeBignum(Form *bignumForm)
{
    if (!IsBignum(bignumForm))
      return bignumForm;
    int v;
    if (BignumFitsInInt(bignumForm->value.bignum, &v))
      return MakeInteger(v);
    return bignumForm;
}

// Returns a temporary PsilBignum pointer for Form `f` -- either the
// already-stored bignum or a freshly-promoted one from an integer.  If a
// promotion happened, *owned is set to the new bignum so the caller can
// free it.  (The hand-rolled backend mallocs limbs; we want to release.)
static const PsilBignum *AsBignum(Form *f, PsilBignum **owned)
{
    if (IsBignum(f)) { *owned = NULL; return f->value.bignum; }
    PsilBignum *promoted = BignumFromInt(IntegerValue(f));
    *owned = promoted;
    return promoted;
}

static void ReleaseOwned(PsilBignum *owned)
{
    if (!owned) return;
#ifdef BIGNUM_USES_GMP
    mpz_clear(owned->value);
    free(owned);
#else
    free(owned->limbs);
    free(owned);
#endif
}

int BignumCompare(Form *x, Form *y)
{
    // Fast path:  both small ints.
    if (IsInteger(x) && IsInteger(y)) {
        int a = IntegerValue(x), b = IntegerValue(y);
        return a < b ? -1 : (a > b ? 1 : 0);
    }
    PsilBignum *ox = NULL, *oy = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    const PsilBignum *b = AsBignum(y, &oy);
    int c = BignumCmpRaw(a, b);
    ReleaseOwned(ox);
    ReleaseOwned(oy);
    return c;
}

int BignumPrint(Form *form, FILE *outstream)
{
    if (!IsBignum(form)) return kPsilError;
    return BignumPrintRaw(form->value.bignum, outstream);
}

double BignumToDouble(Form *form)
{
    if (!IsBignum(form)) return 0.0;
#ifdef BIGNUM_USES_GMP
    return mpz_get_d(form->value.bignum->value);
#else
    const PsilBignum *b = form->value.bignum;
    if (b->sign == 0) return 0.0;
    double v = 0.0;
    for (uint32_t i = b->nlimbs; i > 0; i--)
      v = v * (double) kBnBase + (double) b->limbs[i - 1];
    return b->sign < 0 ? -v : v;
#endif
}

bool BignumFormIsZero(Form *form)
{
    if (IsInteger(form)) return IntegerValue(form) == 0;
    if (IsBignum(form))  return BignumIsZero(form->value.bignum);
    return false;
}


/* ---------------------------------------------------------------------- */
/* Arithmetic primitives.                                                 */
/*                                                                        */
/* Each accepts kPsilInteger or kPsilBignum operands (flonum coercion is  */
/* left to the callers in Primitives.cpp), promotes ints as needed, runs  */
/* the operation, and normalizes the result back to int when it fits.    */
/* ---------------------------------------------------------------------- */

Form *BignumPlus(Form *x, Form *y)
{
    PsilBignum *ox = NULL, *oy = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    const PsilBignum *b = AsBignum(y, &oy);
    PsilBignum *r = BignumAddRaw(a, b);
    ReleaseOwned(ox);
    ReleaseOwned(oy);
    return NormalizeBignum(WrapBignum(r));
}

Form *BignumMinus(Form *x, Form *y)
{
    PsilBignum *ox = NULL, *oy = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    const PsilBignum *b = AsBignum(y, &oy);
    PsilBignum *r = BignumSubRaw(a, b);
    ReleaseOwned(ox);
    ReleaseOwned(oy);
    return NormalizeBignum(WrapBignum(r));
}

Form *BignumNegate(Form *x)
{
    PsilBignum *ox = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    PsilBignum *r = BignumNegRaw(a);
    ReleaseOwned(ox);
    return NormalizeBignum(WrapBignum(r));
}

Form *BignumTimes(Form *x, Form *y)
{
    PsilBignum *ox = NULL, *oy = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    const PsilBignum *b = AsBignum(y, &oy);
    PsilBignum *r = BignumMulRaw(a, b);
    ReleaseOwned(ox);
    ReleaseOwned(oy);
    return NormalizeBignum(WrapBignum(r));
}

Form *BignumDivide(Form *x, Form *y)
{
    PsilBignum *ox = NULL, *oy = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    const PsilBignum *b = AsBignum(y, &oy);
    if (BignumIsZero(b)) {
        ReleaseOwned(ox);
        ReleaseOwned(oy);
        return ErrorForm("BignumDivide():  Division by zero!\n");
    }
    PsilBignum *rmag = NULL;
    PsilBignum *q = BignumDivModRaw(a, b, &rmag);
    if (rmag) { ReleaseOwned(rmag); }
    ReleaseOwned(ox);
    ReleaseOwned(oy);
    return NormalizeBignum(WrapBignum(q));
}

Form *BignumRemainder(Form *x, Form *y)
{
    PsilBignum *ox = NULL, *oy = NULL;
    const PsilBignum *a = AsBignum(x, &ox);
    const PsilBignum *b = AsBignum(y, &oy);
    if (BignumIsZero(b)) {
        ReleaseOwned(ox);
        ReleaseOwned(oy);
        return ErrorForm("BignumRemainder():  Division by zero!\n");
    }
    PsilBignum *rmag = NULL;
    PsilBignum *q = BignumDivModRaw(a, b, &rmag);
    if (q) {
#ifdef BIGNUM_USES_GMP
        mpz_clear(q->value); free(q);
#else
        free(q->limbs); free(q);
#endif
    }
    ReleaseOwned(ox);
    ReleaseOwned(oy);
    return NormalizeBignum(WrapBignum(rmag));
}

Form *BignumAdd1(Form *x)
{
    Form *one = MakeInteger(1);
    return BignumPlus(x, one);
}

Form *BignumSub1(Form *x)
{
    Form *one = MakeInteger(1);
    return BignumMinus(x, one);
}
