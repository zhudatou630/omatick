package tdxsvc

import (
	"testing"
	"time"

	"github.com/injoyai/tdx/protocol"
)

func TestApplyGbbqAdjustETFSplitAndDividend(t *testing.T) {
	t.Run("ETF 1-for-3 split (sh588170 Category 11) preserves 3 decimals", func(t *testing.T) {
		ks := protocol.Klines{
			{Time: time.Date(2026, 7, 3, 15, 0, 0, 0, cstZone), Open: protocol.Yuan(3.600), High: protocol.Yuan(3.735), Low: protocol.Yuan(3.503), Close: protocol.Yuan(3.579)},
			{Time: time.Date(2026, 7, 6, 15, 0, 0, 0, cstZone), Open: protocol.Yuan(1.212), High: protocol.Yuan(1.232), Low: protocol.Yuan(1.149), Close: protocol.Yuan(1.192)},
		}
		gbbq := []*protocol.Gbbq{
			{Code: "sh588170", Time: time.Date(2026, 7, 6, 15, 0, 0, 0, cstZone), Category: 11, C3: 3},
		}

		qfq := applyGbbqAdjust(ks, gbbq, "qfq", 3)
		if got := qfq[0].Close.Float64(); got != 1.193 {
			t.Fatalf("QFQ pre-split close = %.3f, want 1.193", got)
		}
		if got := qfq[0].Open.Float64(); got != 1.200 {
			t.Fatalf("QFQ pre-split open = %.3f, want 1.200", got)
		}
		if got := qfq[1].Open.Float64(); got != 1.212 {
			t.Fatalf("QFQ post-split open = %.3f, want 1.212", got)
		}

		hfq := applyGbbqAdjust(ks, gbbq, "hfq", 3)
		if got := hfq[0].Close.Float64(); got != 3.579 {
			t.Fatalf("HFQ pre-split close = %.3f, want 3.579", got)
		}
		if got := hfq[1].Open.Float64(); got != 3.636 {
			t.Fatalf("HFQ post-split open = %.3f, want 3.636", got)
		}
	})

	t.Run("ETF dividend (Category 1) and pre-listing Category 11 ignored", func(t *testing.T) {
		ks := protocol.Klines{
			{Time: time.Date(2026, 1, 16, 15, 0, 0, 0, cstZone), Open: protocol.Yuan(4.905), High: protocol.Yuan(4.919), Low: protocol.Yuan(4.838), Close: protocol.Yuan(4.859)},
			{Time: time.Date(2026, 1, 19, 15, 0, 0, 0, cstZone), Open: protocol.Yuan(4.737), High: protocol.Yuan(4.769), Low: protocol.Yuan(4.718), Close: protocol.Yuan(4.738)},
		}
		gbbq := []*protocol.Gbbq{
			// Pre-listing share conversion before first trading bar must not affect bars
			{Code: "sh510300", Time: time.Date(2012, 5, 15, 15, 0, 0, 0, cstZone), Category: 11, C3: 0.37095},
			// 10 units pay 1.23 yuan => 0.123 yuan/unit
			{Code: "sh510300", Time: time.Date(2026, 1, 19, 15, 0, 0, 0, cstZone), Category: 1, C1: 1.230000019},
			// Future dividend must be ignored
			{Code: "sh510300", Time: time.Date(2027, 1, 20, 15, 0, 0, 0, cstZone), Category: 1, C1: 2.0},
		}

		qfq := applyGbbqAdjust(ks, gbbq, "qfq", 3)
		if got := qfq[0].Close.Float64(); got != 4.736 {
			t.Fatalf("QFQ pre-dividend close = %.3f, want 4.736", got)
		}
		if got := qfq[1].Close.Float64(); got != 4.738 {
			t.Fatalf("QFQ ex-day close = %.3f, want 4.738", got)
		}
	})

	t.Run("stock QFQ matches protocol.ApplyQFQ", func(t *testing.T) {
		ks := protocol.Klines{
			{Time: time.Date(2025, 6, 1, 15, 0, 0, 0, cstZone), Open: protocol.Yuan(100), High: protocol.Yuan(102), Low: protocol.Yuan(99), Close: protocol.Yuan(101), Last: protocol.Yuan(100)},
			{Time: time.Date(2025, 6, 2, 15, 0, 0, 0, cstZone), Open: protocol.Yuan(49.5), High: protocol.Yuan(51), Low: protocol.Yuan(49), Close: protocol.Yuan(50.5), Last: protocol.Yuan(101)},
		}
		gbbq := []*protocol.Gbbq{
			{Code: "sh600519", Time: time.Date(2025, 6, 2, 15, 0, 0, 0, cstZone), Category: 1, C1: 20, C3: 10}, // 10送10派20
		}
		want := protocol.ApplyQFQ(ks, protocol.XRXDs{gbbq[0].XRXD()}.Pre(ks).Factors())
		got := applyGbbqAdjust(ks, gbbq, "qfq", 2)
		for i := range want {
			if got[i].Open != want[i].Open || got[i].High != want[i].High || got[i].Low != want[i].Low || got[i].Close != want[i].Close {
				t.Fatalf("bar %d mismatch: got (%v,%v,%v,%v), want (%v,%v,%v,%v)",
					i, got[i].Open, got[i].High, got[i].Low, got[i].Close,
					want[i].Open, want[i].High, want[i].Low, want[i].Close)
			}
		}
	})
}
