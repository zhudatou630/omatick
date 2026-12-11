package tdxsvc

import (
	"testing"
	"time"

	"github.com/injoyai/tdx/protocol"
)

func TestDetectAuctionFromBook(t *testing.T) {
	morningAuction := time.Date(2026, 12, 11, 9, 18, 30, 0, cstZone)
	closingAuction := time.Date(2026, 12, 11, 14, 58, 10, 0, cstZone)
	continuous := time.Date(2026, 12, 11, 10, 30, 0, 0, cstZone)
	afterClose := time.Date(2026, 12, 11, 15, 10, 0, 0, cstZone)

	t.Run("morning opening auction with sell unmatched", func(t *testing.T) {
		bids := []OrderLevel{{1525, 14}, {0, 0}, {0, 0}, {0, 0}, {0, 0}}
		asks := []OrderLevel{{1525, 14}, {0, 71}, {0, 0}, {0, 0}, {0, 0}}
		ok, price, match, unm, side := detectAuctionFromBook(false, 0, bids, asks, morningAuction)
		if !ok || price != 1525 || match != 14 || unm != 71 || side != "sell" {
			t.Fatalf("got (%v, %v, %d, %d, %q), want (true, 1525, 14, 71, sell)", ok, price, match, unm, side)
		}
	})

	t.Run("morning opening auction with buy unmatched (ETF 3 decimals)", func(t *testing.T) {
		bids := []OrderLevel{{4.07, 23273}, {0, 2768}}
		asks := []OrderLevel{{4.07, 23273}, {0, 0}}
		ok, price, match, unm, side := detectAuctionFromBook(false, 0, bids, asks, morningAuction)
		if !ok || price != 4.07 || match != 23273 || unm != 2768 || side != "buy" {
			t.Fatalf("got (%v, %v, %d, %d, %q), want (true, 4.07, 23273, 2768, buy)", ok, price, match, unm, side)
		}
	})

	t.Run("closing auction 14:58 with non-zero last price", func(t *testing.T) {
		bids := []OrderLevel{{12.10, 500}, {0, 120}}
		asks := []OrderLevel{{12.10, 500}, {0, 0}}
		ok, price, match, unm, side := detectAuctionFromBook(false, 12.08, bids, asks, closingAuction)
		if !ok || price != 12.10 || match != 500 || unm != 120 || side != "buy" {
			t.Fatalf("got (%v, %v, %d, %d, %q), want (true, 12.10, 500, 120, buy)", ok, price, match, unm, side)
		}
	})

	t.Run("index is ignored even when bid/ask slots match", func(t *testing.T) {
		bids := []OrderLevel{{3649.64, 0}, {0, 0}}
		asks := []OrderLevel{{3649.64, 0}, {0, 0}}
		ok, _, _, _, _ := detectAuctionFromBook(true, 3649.64, bids, asks, morningAuction)
		if ok {
			t.Fatalf("expected index not to trigger auction detection")
		}
	})

	t.Run("normal continuous trading does not trigger", func(t *testing.T) {
		bids := []OrderLevel{{12.08, 100}, {12.07, 200}}
		asks := []OrderLevel{{12.09, 150}, {12.10, 300}}
		ok, _, _, _, _ := detectAuctionFromBook(false, 12.09, bids, asks, continuous)
		if ok {
			t.Fatalf("expected continuous book not to trigger auction")
		}
	})

	t.Run("limit-up continuous trading does not trigger", func(t *testing.T) {
		bids := []OrderLevel{{13.30, 50000}, {13.29, 100}}
		asks := []OrderLevel{{0, 0}, {0, 0}}
		ok, _, _, _, _ := detectAuctionFromBook(false, 13.30, bids, asks, continuous)
		if ok {
			t.Fatalf("expected limit-up book not to trigger auction")
		}
	})

	t.Run("after close with non-zero price does not trigger", func(t *testing.T) {
		bids := []OrderLevel{{12.10, 500}, {0, 0}}
		asks := []OrderLevel{{12.10, 500}, {0, 0}}
		ok, _, _, _, _ := detectAuctionFromBook(false, 12.10, bids, asks, afterClose)
		if ok {
			t.Fatalf("expected after-close quote not to trigger auction")
		}
	})

	t.Run("suspended stock with zero bids does not trigger", func(t *testing.T) {
		bids := []OrderLevel{{0, 0}, {0, 0}}
		asks := []OrderLevel{{0, 0}, {0, 0}}
		ok, _, _, _, _ := detectAuctionFromBook(false, 0, bids, asks, morningAuction)
		if ok {
			t.Fatalf("expected suspended stock not to trigger auction")
		}
	})
}

func TestBuildCallAuctionPoints(t *testing.T) {
	list := []*protocol.CallAuction{
		{Time: time.Date(2026, 12, 11, 9, 15, 9, 0, cstZone), Price: protocol.Yuan(12.08), Match: 787, Unmatched: 77, Flag: 1},
		{Time: time.Date(2026, 12, 11, 9, 15, 0, 0, cstZone), Price: protocol.Yuan(12.09), Match: 114, Unmatched: 110, Flag: -1},
		// Duplicate timestamp should keep latest
		{Time: time.Date(2026, 12, 11, 9, 15, 9, 0, cstZone), Price: protocol.Yuan(12.06), Match: 800, Unmatched: 50, Flag: -1},
		// Afternoon closing auction record should be filtered out from morning curve
		{Time: time.Date(2026, 12, 11, 14, 58, 0, 0, cstZone), Price: protocol.Yuan(12.20), Match: 900, Unmatched: 10, Flag: 1},
	}

	pts := buildCallAuctionPoints(list, "2026-12-11", 2, 12.09)
	if len(pts) != 2 {
		t.Fatalf("len(pts) = %d, want 2", len(pts))
	}
	if pts[0].Label != "09:15:00" || pts[0].Price != 12.09 || pts[0].ChangePct != 0 || pts[0].Side != "sell" || !pts[0].Auction || pts[0].AvgPrice != 0 {
		t.Fatalf("unexpected pts[0]: %+v", pts[0])
	}
	if pts[1].Label != "09:15:09" || pts[1].Price != 12.06 || pts[1].Volume != 800 || pts[1].Unmatched != 50 || pts[1].Side != "sell" {
		t.Fatalf("unexpected pts[1]: %+v", pts[1])
	}
	wantPct := -0.25 // (12.06 - 12.09) / 12.09 * 100 = -0.2481 -> -0.25
	if pts[1].ChangePct != wantPct {
		t.Fatalf("pts[1].ChangePct = %v, want %v", pts[1].ChangePct, wantPct)
	}
}

func TestHasContinuousMinuteBars(t *testing.T) {
	today := "2026-12-11"
	preOpen := time.Date(2026, 12, 11, 9, 22, 0, 0, cstZone)
	postOpen := time.Date(2026, 12, 11, 9, 31, 0, 0, cstZone)

	placeholder := protocol.Klines{
		{Time: time.Date(2026, 12, 10, 15, 0, 0, 0, cstZone), Volume: 100},
		{Time: time.Date(2026, 12, 11, 9, 31, 0, 0, cstZone), Volume: 0},
	}
	if hasContinuousMinuteBars(placeholder, today, preOpen) {
		t.Fatalf("09:31 zero-volume placeholder before 09:30 should not count as continuous bars")
	}

	firstLive := protocol.Klines{
		{Time: time.Date(2026, 12, 11, 9, 31, 0, 0, cstZone), Volume: 120},
	}
	if !hasContinuousMinuteBars(firstLive, today, postOpen) {
		t.Fatalf("09:31 non-zero bar at 09:31 should count as continuous")
	}
	if hasContinuousMinuteBars(firstLive, today, preOpen) {
		t.Fatalf("single bar before 09:30 should not suppress auction curve")
	}
}

func TestAuctionTimeWindows(t *testing.T) {
	if !isAuctionTimeWindow(time.Date(2026, 12, 11, 9, 20, 0, 0, cstZone)) {
		t.Fatalf("09:20 Friday should be in auction window")
	}
	if !isAuctionTimeWindow(time.Date(2026, 12, 11, 14, 58, 0, 0, cstZone)) {
		t.Fatalf("14:58 Friday should be in closing auction window")
	}
	if isAuctionTimeWindow(time.Date(2026, 12, 11, 10, 0, 0, 0, cstZone)) {
		t.Fatalf("10:00 Friday should not be in auction window")
	}
	if isAuctionTimeWindow(time.Date(2026, 12, 12, 9, 20, 0, 0, cstZone)) {
		t.Fatalf("Saturday should not be in auction window")
	}
	if !isPreContinuousWindow(time.Date(2026, 12, 11, 9, 27, 0, 0, cstZone)) {
		t.Fatalf("09:27 Friday should be in pre-continuous window")
	}
	if isPreContinuousWindow(time.Date(2026, 12, 11, 9, 31, 0, 0, cstZone)) {
		t.Fatalf("09:31 Friday should not be in pre-continuous window")
	}
}
