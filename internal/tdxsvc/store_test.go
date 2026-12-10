package tdxsvc

import (
	"path/filepath"
	"testing"
	"time"

	"github.com/injoyai/tdx/protocol"
)

func TestKlineStoreRoundTripAndEmptyGuard(t *testing.T) {
	dbPath := filepath.Join(t.TempDir(), "kline.db")
	st, err := openKlineStore(dbPath)
	if err != nil {
		t.Fatalf("openKlineStore: %v", err)
	}
	defer st.Close()

	// Empty full sync must not populate daily_meta
	if err := st.saveDailyKlines("sh600519", nil, time.Now(), true); err != nil {
		t.Fatalf("save empty: %v", err)
	}
	if _, _, ok, err := st.getDailyMeta("sh600519"); err != nil || ok {
		t.Fatalf("expected no meta after empty full sync, got ok=%v err=%v", ok, err)
	}

	d1, _ := parseTDXDateLocal("2026-12-08")
	d2, _ := parseTDXDateLocal("2026-12-09")
	d3, _ := parseTDXDateLocal("2026-12-10")

	syncT1 := time.Date(2026, 12, 9, 15, 10, 0, 0, cstZone)
	bars := protocol.Klines{
		{Time: d1, Last: 99000, Open: 100000, High: 102000, Low: 99500, Close: 101000, Volume: 1000, Amount: 101000000},
		{Time: d2, Last: 0, Open: 101500, High: 103000, Low: 100500, Close: 102000, Volume: 1200, Amount: 122000000},
	}
	if err := st.saveDailyKlines("sh600519", bars, syncT1, true); err != nil {
		t.Fatalf("save full: %v", err)
	}

	gotSync, maxDate, ok, err := st.getDailyMeta("sh600519")
	if err != nil || !ok {
		t.Fatalf("getDailyMeta: ok=%v err=%v", ok, err)
	}
	if maxDate != "2026-12-09" || gotSync.Unix() != syncT1.Unix() {
		t.Fatalf("unexpected meta: maxDate=%q synced=%v", maxDate, gotSync)
	}

	loaded, err := st.loadDailyKlines("sh600519")
	if err != nil {
		t.Fatalf("loadDailyKlines: %v", err)
	}
	if len(loaded) != 2 {
		t.Fatalf("expected 2 bars, got %d", len(loaded))
	}
	if loaded[1].Last != 101000 {
		t.Fatalf("expected stitched Last=101000, got %d", loaded[1].Last)
	}
	if loaded[0].Time.Format("2006-01-02") != "2026-12-08" {
		t.Fatalf("unexpected date: %s", loaded[0].Time.Format("2006-01-02"))
	}

	// Incremental upsert adds d3 and updates d2
	syncT2 := time.Date(2026, 12, 10, 15, 10, 0, 0, cstZone)
	inc := protocol.Klines{
		{Time: d2, Last: 101000, Open: 101500, High: 103500, Low: 100500, Close: 102500, Volume: 1250, Amount: 127000000},
		{Time: d3, Last: 102500, Open: 102500, High: 105000, Low: 102000, Close: 104000, Volume: 1500, Amount: 155000000},
	}
	if err := st.saveDailyKlines("sh600519", inc, syncT2, false); err != nil {
		t.Fatalf("save incremental: %v", err)
	}
	_, maxDate, ok, err = st.getDailyMeta("sh600519")
	if err != nil || !ok || maxDate != "2026-12-10" {
		t.Fatalf("expected maxDate=2026-12-10, got %q (ok=%v, err=%v)", maxDate, ok, err)
	}
	loaded, err = st.loadDailyKlines("sh600519")
	if err != nil || len(loaded) != 3 {
		t.Fatalf("expected 3 bars, got %d (err=%v)", len(loaded), err)
	}
	if loaded[1].Close != 102500 || loaded[2].Close != 104000 {
		t.Fatalf("unexpected closes: %d, %d", loaded[1].Close, loaded[2].Close)
	}
}

func TestKlineStoreGbbqRoundTrip(t *testing.T) {
	dbPath := filepath.Join(t.TempDir(), "kline.db")
	st, err := openKlineStore(dbPath)
	if err != nil {
		t.Fatalf("openKlineStore: %v", err)
	}
	defer st.Close()

	d, _ := parseTDXDateLocal("2025-06-20")
	in := []*protocol.Gbbq{
		{Code: "sh600519", Time: d, Category: 1, C1: 25.0, C2: 0, C3: 0, C4: 0},
	}
	syncT := time.Date(2026, 12, 10, 9, 5, 0, 0, cstZone)
	if err := st.saveGbbq("sh600519", in, syncT); err != nil {
		t.Fatalf("saveGbbq: %v", err)
	}
	out, gotT, found, err := st.loadGbbq("sh600519")
	if err != nil || !found {
		t.Fatalf("loadGbbq: found=%v err=%v", found, err)
	}
	if gotT.Unix() != syncT.Unix() || len(out) != 1 || out[0].C1 != 25.0 || out[0].Time.Format("2006-01-02") != "2025-06-20" {
		t.Fatalf("unexpected gbbq round-trip: %+v", out)
	}
}

func TestMarketTimeWindows(t *testing.T) {
	// Thursday 2026-12-10
	thuPreOpen := time.Date(2026, 12, 10, 8, 30, 0, 0, cstZone)
	thuLunch := time.Date(2026, 12, 10, 12, 0, 0, 0, cstZone)
	thuPostClose := time.Date(2026, 12, 10, 15, 10, 0, 0, cstZone)
	satNoon := time.Date(2026, 12, 12, 12, 0, 0, 0, cstZone) // Saturday

	if isIntradayWindow(thuPreOpen) {
		t.Fatal("08:30 should not be intraday window")
	}
	if !isIntradayWindow(thuLunch) {
		t.Fatal("12:00 lunch break should still be intraday window so morning bar is overlaid")
	}
	if isIntradayWindow(thuPostClose) {
		t.Fatal("15:10 should not be intraday window")
	}
	if isIntradayWindow(satNoon) {
		t.Fatal("Saturday should not be intraday window")
	}

	if isDailyBarFinished("2026-12-10", thuLunch) {
		t.Fatal("today's bar at 12:00 must not be finished")
	}
	if !isDailyBarFinished("2026-12-10", thuPostClose) {
		t.Fatal("today's bar at 15:10 must be finished")
	}
	if !isDailyBarFinished("2026-12-09", thuLunch) {
		t.Fatal("yesterday's bar must be finished")
	}

	// latestWeekdayAt(15:05)
	if got := latestWeekdayAt(thuLunch, 15, 5).Format("2006-01-02 15:04"); got != "2026-12-09 15:05" {
		t.Fatalf("expected Wed 15:05, got %s", got)
	}
	if got := latestWeekdayAt(thuPostClose, 15, 5).Format("2006-01-02 15:04"); got != "2026-12-10 15:05" {
		t.Fatalf("expected Thu 15:05, got %s", got)
	}
	if got := latestWeekdayAt(satNoon, 15, 5).Format("2006-01-02 15:04"); got != "2026-12-11 15:05" {
		t.Fatalf("expected Fri 15:05, got %s", got)
	}

	// Gbbq freshness: Friday 15:30 remains fresh on Saturday, stale on Monday 09:05
	friPost := time.Date(2026, 12, 11, 15, 30, 0, 0, cstZone)
	monOpen := time.Date(2026, 12, 14, 9, 5, 0, 0, cstZone)
	if !isGbbqFresh(friPost, satNoon) {
		t.Fatal("Friday afternoon gbbq should stay fresh on Saturday")
	}
	if isGbbqFresh(friPost, monOpen) {
		t.Fatal("Friday afternoon gbbq should expire on Monday 09:05")
	}
}

func TestBuildKlineBarsTailPrevClosePreserved(t *testing.T) {
	d1, _ := parseTDXDateLocal("2026-12-08")
	d2, _ := parseTDXDateLocal("2026-12-09")
	d3, _ := parseTDXDateLocal("2026-12-10")
	ks := protocol.Klines{
		{Time: d1, Open: 10000, High: 10500, Low: 9900, Close: 10000, Volume: 100, Amount: 100000},
		{Time: d2, Open: 10100, High: 11200, Low: 10000, Close: 11000, Volume: 120, Amount: 132000},
		{Time: d3, Open: 11000, High: 11600, Low: 10900, Close: 11550, Volume: 130, Amount: 150000},
	}
	bars := buildKlineBars(ks, 2, true)
	tail := bars[len(bars)-2:]
	if tail[0].PrevClose != 10.0 || tail[0].Change != 1.0 || tail[0].ChangePct != 10.0 {
		t.Fatalf("unexpected tail[0] prevClose/change: %+v", tail[0])
	}
	if tail[1].PrevClose != 11.0 || tail[1].Change != 0.55 || tail[1].ChangePct != 5.0 {
		t.Fatalf("unexpected tail[1] prevClose/change: %+v", tail[1])
	}
}

func TestOverlayRecentDailyIncludesLateYesterdayBar(t *testing.T) {
	d1, _ := parseTDXDateLocal("2026-12-08")
	d2, _ := parseTDXDateLocal("2026-12-09")
	d3, _ := parseTDXDateLocal("2026-12-10")

	finished := protocol.Klines{
		{Time: d1, Open: 10000, High: 10100, Low: 9900, Close: 10000, Volume: 100, Amount: 100000},
	}
	// Server returns late-published Dec 09 (finished) + live Dec 10 (unsettled at 10:00 CST)
	recent := protocol.Klines{
		{Time: d2, Open: 10000, High: 10500, Low: 9950, Close: 10400, Volume: 120, Amount: 124800},
		{Time: d3, Open: 10400, High: 10800, Low: 10300, Close: 10700, Volume: 80, Amount: 85600},
	}
	now := time.Date(2026, 12, 10, 10, 0, 0, 0, cstZone)
	merged := overlayRecentDaily(finished, recent, now)
	if len(merged) != 3 {
		t.Fatalf("expected 3 bars (including late-published yesterday), got %d", len(merged))
	}
	if merged[1].Time.Format("2006-01-02") != "2026-12-09" || merged[2].Time.Format("2006-01-02") != "2026-12-10" {
		t.Fatalf("unexpected dates: %s, %s", merged[1].Time.Format("2006-01-02"), merged[2].Time.Format("2006-01-02"))
	}
	if merged[2].Last != 10400 {
		t.Fatalf("expected today's Last=10400 (from Dec 09), got %d", merged[2].Last)
	}
}

func TestNormalizeIntradayDedupPreservesPrevClose(t *testing.T) {
	t1 := time.Date(2026, 12, 10, 9, 35, 0, 0, time.Local)
	t2 := time.Date(2026, 12, 10, 9, 40, 0, 0, time.Local)
	t3 := time.Date(2026, 12, 10, 9, 45, 0, 0, time.Local)

	// Overlapping pages produce duplicate t2 bars where one copy has Last=0 (page boundary);
	// dedup before buildKlineBars must preserve stitched prevClose & change.
	raw := protocol.Klines{
		{Time: t1, Last: 0, Open: 10000, High: 10100, Low: 9900, Close: 10000, Volume: 10, Amount: 10000},
		{Time: t2, Last: 10000, Open: 10000, High: 10600, Low: 10000, Close: 10500, Volume: 20, Amount: 21000},
		{Time: t2, Last: 0, Open: 10000, High: 10600, Low: 10000, Close: 10500, Volume: 20, Amount: 21000},
		{Time: t3, Last: 10500, Open: 10500, High: 11000, Low: 10400, Close: 10800, Volume: 30, Amount: 32000},
	}
	norm := normalizeIntradaySlice(raw)
	if len(norm) != 3 {
		t.Fatalf("expected 3 deduped intraday bars, got %d", len(norm))
	}
	bars := buildKlineBars(norm[:2], 2, false)
	if len(bars) != 2 {
		t.Fatalf("expected 2 built bars, got %d", len(bars))
	}
	if bars[1].PrevClose != 10.0 || bars[1].Change != 0.5 || bars[1].ChangePct != 5.0 {
		t.Fatalf("unexpected deduped bar change: %+v", bars[1])
	}
}
