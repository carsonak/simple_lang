// Big numbers: pi by the Chudnovsky series, a harmonic sum, and a modular power.
package main

import (
	"fmt"
	"math/big"
	"os"
	"strconv"
)

type term struct{ p, q, t *big.Int }

func split(a, b int64) term {
	if b-a == 1 {
		if a == 0 {
			return term{big.NewInt(1), big.NewInt(1), big.NewInt(13591409)}
		}
		k := big.NewInt(a)
		p := new(big.Int).Mul(new(big.Int).Sub(new(big.Int).Mul(big.NewInt(6), k), big.NewInt(5)),
			new(big.Int).Sub(new(big.Int).Mul(big.NewInt(2), k), big.NewInt(1)))
		p.Mul(p, new(big.Int).Sub(new(big.Int).Mul(big.NewInt(6), k), big.NewInt(1)))
		q := new(big.Int).Mul(k, k)
		q.Mul(q, k)
		q.Mul(q, big.NewInt(10939058860032000))
		t := new(big.Int).Add(big.NewInt(13591409), new(big.Int).Mul(big.NewInt(545140134), k))
		t.Mul(t, p)
		if a%2 == 1 {
			t.Neg(t)
		}
		return term{p, q, t}
	}
	mid := (a + b) / 2
	l, r := split(a, mid), split(mid, b)
	t := new(big.Int).Mul(l.t, r.q)
	t.Add(t, new(big.Int).Mul(l.p, r.t))
	return term{new(big.Int).Mul(l.p, r.p), new(big.Int).Mul(l.q, r.q), t}
}

func main() {
	terms := int64(20000)
	if len(os.Args) > 1 {
		terms, _ = strconv.ParseInt(os.Args[1], 10, 64)
	}
	// Decimal digits to bits.
	prec := uint(float64(terms*14)*3.3219280948873622) + 64

	s := split(0, terms)
	f := func(x *big.Int) *big.Float { return new(big.Float).SetPrec(prec).SetInt(x) }
	scale := new(big.Float).SetPrec(prec).SetInt64(10005)
	scale.Sqrt(scale)
	scale.Mul(scale, new(big.Float).SetPrec(prec).SetInt64(426880))
	pi := new(big.Float).SetPrec(prec).Mul(scale, f(s.q))
	pi.Quo(pi, f(s.t))

	last := int64(10)
	if terms > 100 {
		last = terms / 10
	}
	h := new(big.Rat)
	for k := int64(1); k <= last; k++ {
		h.Add(h, big.NewRat(1, k))
	}

	p := new(big.Int).Sub(new(big.Int).Lsh(big.NewInt(1), 521), big.NewInt(1))
	e := new(big.Int).Add(new(big.Int).Lsh(big.NewInt(1), 256), big.NewInt(17))
	mp := new(big.Int).Exp(big.NewInt(65537), e, p)

	fmt.Printf("bignum terms=%d pi_head=%s harmonic_num_bits=%d mp_mod=%s\n", terms,
		// Only the head is printed: converting every digit would dominate.
		new(big.Float).SetPrec(128).Set(pi).Text('f', 18), h.Num().BitLen(),
		new(big.Int).Mod(mp, big.NewInt(1_000_000_007)).String())
}
