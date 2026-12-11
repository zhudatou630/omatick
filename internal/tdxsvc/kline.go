package tdxsvc

import (
	"fmt"
	"math"
	"sort"
	"strings"
	"time"

	"github.com/injoyai/tdx"
	"github.com/injoyai/tdx/protocol"
)

type KlineBar struct {
	Time      any     `json:"time"`  // "YYYY-MM-DD" for day/week/month, or int64 (market wall-clock unix) for intraday
	Label     string  `json:"label"` // Human-readable timestamp
	Open      float64 `json:"open"`
	High      float64 `json:"high"`
	Low       float64 `json:"low"`
	Close     float64 `json:"close"`
	PrevClose float64 `json:"prevClose"`
	Change    float64 `json:"change"`
	ChangePct float64 `json:"changePct"`
	Volume    int64   `json:"volume"` // 手 (lots of 100 shares)
	Amount    float64 `json:"amount"` // 元
}

type KlineResponse struct {
	Code    string     `json:"code"`
	Name    string     `json:"name"`
	Kind    string     `json:"kind"`
	Decimal int8       `json:"decimal"`
	Period  string     `json:"period"`
	Adjust  string     `json:"adjust"`
	Count   int        `json:"count"`
	HasMore bool       `json:"hasMore"`
	Bars    []KlineBar `json:"bars"`
}

type KlineOptions struct {
	Limit        int   // <=0 returns full history for day/week/month, or 600 for intraday
	Tail         int   // >0 returns only the last Tail bars with accurate prevClose (for live polling)
	Before       int64 // >0 (intraday only): return bars strictly earlier than this wall-clock unix timestamp
	Offset       int   // >=0 (intraday only): TDX start-offset hint for cursor pagination
	ForceRefresh bool  // forces incremental catch-up sync + gbbq refresh
}

var cstZone = time.FixedZone("CST", 8*3600)

// isIntradayWindow returns true on weekdays between 09:15 and 15:05 CST (including lunch break),
// when today's daily bar may exist as a live/unsettled bar on TDX.
func isIntradayWindow(now time.Time) bool {
	t := now.In(cstZone)
	wd := t.Weekday()
	if wd == time.Saturday || wd == time.Sunday {
		return false
	}
	mins := t.Hour()*60 + t.Minute()
	return mins >= 9*60+15 && mins < 15*60+5
}

func isDailyBarFinished(barDate string, now time.Time) bool {
	t := now.In(cstZone)
	today := t.Format("2006-01-02")
	if barDate < today {
		return true
	}
	if barDate > today {
		return false
	}
	// barDate == today: finished once past 15:05 CST
	mins := t.Hour()*60 + t.Minute()
	return mins >= 15*60+5
}

func (s *Service) GetKline(rawCode, period, adjust string, opts KlineOptions) (*KlineResponse, error) {
	code, err := s.NormalizeCode(rawCode)
	if err != nil {
		return nil, err
	}
	entry, _ := s.Lookup(code)
	if entry.Decimal == 0 {
		entry.Decimal = 2
	}

	period = strings.ToLower(strings.TrimSpace(period))
	if period == "" {
		period = "day"
	}
	adjust = strings.ToLower(strings.TrimSpace(adjust))
	canAdjust := supportsAdjust(code)
	isIndex := protocol.IsIndex(code)
	isDailyOrAbove := period == "day" || period == "week" || period == "month"

	if adjust == "" {
		if canAdjust && isDailyOrAbove {
			adjust = "qfq"
		} else {
			adjust = "none"
		}
	}
	if !canAdjust || !isDailyOrAbove {
		adjust = "none"
	}

	var klines protocol.Klines
	var outLimit int
	var hasMore bool

	if isDailyOrAbove {
		if opts.Tail == 0 && opts.Before > 0 {
			// Day/week/month already return full history on initial load
			return &KlineResponse{
				Code:    code,
				Name:    entry.Name,
				Kind:    entry.Kind,
				Decimal: entry.Decimal,
				Period:  period,
				Adjust:  adjust,
				Count:   0,
				HasMore: false,
				Bars:    []KlineBar{},
			}, nil
		}
		if opts.Tail > 0 {
			outLimit = opts.Tail
		} else if opts.Limit > 0 {
			outLimit = opts.Limit
		}

		klines, err = s.loadDailyWithLive(code, isIndex, opts.ForceRefresh, opts.Tail > 0)
		if err != nil {
			return nil, err
		}
		if canAdjust && (adjust == "qfq" || adjust == "hfq") {
			klines, err = s.applyAdjust(code, klines, adjust, entry.Decimal, opts.ForceRefresh)
			if err != nil {
				return nil, err
			}
		}
		if period == "week" {
			klines = aggregateKlines(klines, "week")
		} else if period == "month" {
			klines = aggregateKlines(klines, "month")
		}
	} else {
		if opts.Tail > 0 {
			outLimit = opts.Tail
			fetchWant := outLimit + 1
			klines, err = s.fetchRawKlines(code, isIndex, period, fetchWant)
			if err != nil {
				return nil, err
			}
			klines = normalizeIntradaySlice(klines)
		} else if opts.Before > 0 {
			outLimit = opts.Limit
			if outLimit <= 0 {
				outLimit = 600
			}
			if outLimit > 1600 {
				outLimit = 1600
			}
			klines, hasMore, err = s.fetchIntradayBefore(code, isIndex, period, opts.Before, opts.Offset, outLimit)
			if err != nil {
				return nil, err
			}
		} else {
			if opts.Limit > 0 {
				outLimit = opts.Limit
			} else {
				outLimit = 600
			}
			// Fetch one extra prior bar so the earliest returned bar has an accurate prevClose
			fetchWant := outLimit + 1
			klines, err = s.fetchRawKlines(code, isIndex, period, fetchWant)
			if err != nil {
				return nil, err
			}
			klines = normalizeIntradaySlice(klines)
			hasMore = len(klines) > outLimit
		}
	}

	sort.Slice(klines, func(i, j int) bool {
		return klines[i].Time.Before(klines[j].Time)
	})

	if opts.Tail > 0 && len(klines) > opts.Tail+2 {
		klines = klines[len(klines)-(opts.Tail+2):]
	}

	bars := buildKlineBars(klines, entry.Decimal, isDailyOrAbove)
	if outLimit > 0 && len(bars) > outLimit {
		bars = bars[len(bars)-outLimit:]
	}

	return &KlineResponse{
		Code:    code,
		Name:    entry.Name,
		Kind:    entry.Kind,
		Decimal: entry.Decimal,
		Period:  period,
		Adjust:  adjust,
		Count:   len(bars),
		HasMore: hasMore,
		Bars:    bars,
	}, nil
}

func intradayWallUnix(t time.Time) int64 {
	return time.Date(t.Year(), t.Month(), t.Day(), t.Hour(), t.Minute(), 0, 0, time.UTC).Unix()
}

func buildKlineBars(klines protocol.Klines, decimal int8, isDailyOrAbove bool) []KlineBar {
	bars := make([]KlineBar, 0, len(klines))
	seen := make(map[string]int, len(klines))
	var prevClose float64

	for _, k := range klines {
		if k == nil {
			continue
		}
		t := k.Time
		var tVal any
		var key, label string
		if isDailyOrAbove {
			// TDX protocol decodes calendar dates at 15:00 local time; format directly without TZ shift
			key = t.Format("2006-01-02")
			tVal = key
			label = key
		} else {
			// TDX protocol decodes China market wall-clock digits into local time; pack into UTC unix for lightweight-charts
			wallUnix := intradayWallUnix(t)
			key = fmt.Sprintf("%d", wallUnix)
			tVal = wallUnix
			label = t.Format("2006-01-02 15:04")
		}

		o := roundPrice(k.Open.Float64(), decimal)
		h := roundPrice(k.High.Float64(), decimal)
		l := roundPrice(k.Low.Float64(), decimal)
		cl := roundPrice(k.Close.Float64(), decimal)

		pc := prevClose
		if pc == 0 && k.Last != 0 {
			pc = roundPrice(k.Last.Float64(), decimal)
		}
		var chg, chgPct float64
		if pc != 0 {
			chg = roundPrice(cl-pc, decimal)
			chgPct = math.Round((cl-pc)/math.Abs(pc)*10000) / 100
		}

		bar := KlineBar{
			Time:      tVal,
			Label:     label,
			Open:      o,
			High:      h,
			Low:       l,
			Close:     cl,
			PrevClose: pc,
			Change:    chg,
			ChangePct: chgPct,
			Volume:    k.Volume,
			Amount:    math.Round(k.Amount.Float64()*100) / 100,
		}

		if idx, exists := seen[key]; exists {
			bars[idx] = bar
		} else {
			seen[key] = len(bars)
			bars = append(bars, bar)
		}
		prevClose = cl
	}
	return bars
}

// loadDailyWithLive returns raw (unadjusted) daily klines by combining:
// 1. Finished historical daily bars cached in SQLite (+ hot RAM cache), synced incrementally when stale.
// 2. Today's live/partial bar fetched via a tiny 2-bar TDX packet during weekday 09:15-15:05 CST.
// Never holds any SQLite connection/transaction across TDX network I/O.
func (s *Service) loadDailyWithLive(code string, isIndex, forceRefresh, isTailPoll bool) (protocol.Klines, error) {
	now := time.Now()
	lastClose := latestWeekdayAt(now, 15, 5)
	needLive := isIntradayWindow(now)

	// Fast path: hot RAM cache is already fresh through the last market close
	if !forceRefresh {
		if hotBars, syncedAt, ok := s.getDailyHot(code); ok && !syncedAt.Before(lastClose) {
			return s.overlayDailyLive(code, isIndex, hotBars, now, needLive, isTailPoll)
		}
	}

	// Slow/sync path: coalesce concurrent requests for the same symbol
	mu := s.symbolLock(code)
	mu.Lock()
	defer mu.Unlock()

	// Re-check hot cache after acquiring per-symbol lock
	if !forceRefresh {
		if hotBars, syncedAt, ok := s.getDailyHot(code); ok && !syncedAt.Before(lastClose) {
			return s.overlayDailyLive(code, isIndex, hotBars, now, needLive, isTailPoll)
		}
	}

	// Fallback if store is unavailable
	if s.store == nil {
		all, err := s.fetchAllDaily(code, isIndex)
		if err != nil {
			return nil, err
		}
		stitchKlineLast(all)
		return all, nil
	}

	syncedAt, maxDate, hasMeta, err := s.store.getDailyMeta(code)
	if err != nil {
		return nil, fmt.Errorf("read daily meta: %w", err)
	}

	// Case 1: Cold miss — fetch full daily history from TDX
	if !hasMeta {
		all, err := s.fetchAllDaily(code, isIndex)
		if err != nil {
			return nil, fmt.Errorf("fetch day kline: %w", err)
		}
		finished, live := splitFinishedDaily(all, now)
		if len(finished) > 0 {
			syncTime := time.Now()
			if err := s.store.saveDailyKlines(code, finished, syncTime, true); err != nil {
				return nil, fmt.Errorf("save daily klines: %w", err)
			}
			stitchKlineLast(finished)
			s.setDailyHot(code, finished, syncTime)
		}
		return mergeDailyLive(finished, live), nil
	}

	// Case 2: Cached history is already up to date through lastClose
	if !forceRefresh && !syncedAt.Before(lastClose) {
		finished, err := s.store.loadDailyKlines(code)
		if err != nil {
			return nil, fmt.Errorf("load daily klines: %w", err)
		}
		s.setDailyHot(code, finished, syncedAt)
		return s.overlayDailyLive(code, isIndex, finished, now, needLive, isTailPoll)
	}

	// Case 3: Stale (or forceRefresh) — incremental catch-up from TDX since maxDate
	fetched, fetchErr := s.fetchDailyCatchup(code, isIndex, maxDate)
	if fetchErr != nil {
		if forceRefresh || isTailPoll {
			return nil, fmt.Errorf("sync day kline: %w", fetchErr)
		}
		// Local-first fallback: serve cached SQLite history on transient TDX failure
		finished, err := s.store.loadDailyKlines(code)
		if err != nil {
			return nil, fmt.Errorf("load cached daily klines: %w", err)
		}
		s.setDailyHot(code, finished, syncedAt)
		return cloneKlines(finished), nil
	}

	newFinishedAll, live := splitFinishedDaily(fetched, now)
	newFinished := make(protocol.Klines, 0, len(newFinishedAll))
	for _, k := range newFinishedAll {
		d := k.Time.Format("2006-01-02")
		if d >= maxDate {
			newFinished = append(newFinished, k)
		}
	}

	syncTime := time.Now()
	if err := s.store.saveDailyKlines(code, newFinished, syncTime, false); err != nil {
		return nil, fmt.Errorf("save incremental daily klines: %w", err)
	}

	finished, err := s.store.loadDailyKlines(code)
	if err != nil {
		return nil, fmt.Errorf("reload daily klines: %w", err)
	}
	s.setDailyHot(code, finished, syncTime)
	return mergeDailyLive(finished, live), nil
}

func (s *Service) overlayDailyLive(code string, isIndex bool, finished protocol.Klines, now time.Time, needLive, strict bool) (protocol.Klines, error) {
	if !needLive {
		return cloneKlines(finished), nil
	}
	recent, err := s.fetchDailyTail(code, isIndex, 2)
	if err != nil {
		if strict {
			return nil, fmt.Errorf("fetch live daily bar: %w", err)
		}
		return cloneKlines(finished), nil
	}
	return overlayRecentDaily(finished, recent, now), nil
}

func overlayRecentDaily(finished, recent protocol.Klines, now time.Time) protocol.Klines {
	lastFinishedDate := ""
	if len(finished) > 0 {
		lastFinishedDate = finished[len(finished)-1].Time.Format("2006-01-02")
	}
	toOverlay := make(protocol.Klines, 0, len(recent))
	for _, k := range recent {
		if k == nil {
			continue
		}
		d := k.Time.Format("2006-01-02")
		// Include today's unsettled bar AND any recently published finished bar newer than our cached tail
		if !isDailyBarFinished(d, now) || d > lastFinishedDate {
			toOverlay = append(toOverlay, k)
		}
	}
	return mergeDailyLive(finished, toOverlay)
}

func (s *Service) fetchAllDaily(code string, isIndex bool) (protocol.Klines, error) {
	var resp *protocol.KlineResp
	err := s.pool.Do(func(c *tdx.Client) error {
		var e error
		if isIndex {
			resp, e = c.GetIndexAll(protocol.TypeKlineDay, code)
		} else {
			resp, e = c.GetKlineDayAll(code)
		}
		return e
	})
	if err != nil {
		return nil, err
	}
	if resp == nil {
		return nil, nil
	}
	return normalizeDailySlice(resp.List), nil
}

func (s *Service) fetchDailyTail(code string, isIndex bool, count uint16) (protocol.Klines, error) {
	var resp *protocol.KlineResp
	err := s.pool.Do(func(c *tdx.Client) error {
		var e error
		if isIndex {
			resp, e = c.GetIndex(protocol.TypeKlineDay, code, 0, count)
		} else {
			resp, e = c.GetKline(protocol.TypeKlineDay, code, 0, count)
		}
		return e
	})
	if err != nil {
		return nil, err
	}
	if resp == nil {
		return nil, nil
	}
	return normalizeDailySlice(resp.List), nil
}

// fetchDailyCatchup paginates backwards from start=0 until reaching bars <= maxDate.
func (s *Service) fetchDailyCatchup(code string, isIndex bool, maxDate string) (protocol.Klines, error) {
	firstPage := uint16(800)
	if maxT, ok := parseTDXDateLocal(maxDate); ok {
		daysGap := int(time.Since(maxT).Hours() / 24)
		if daysGap >= 0 && daysGap <= 30 {
			firstPage = 60
		}
	}

	var all protocol.Klines
	err := s.pool.Do(func(c *tdx.Client) error {
		var start uint16
		for {
			cnt := uint16(800)
			if start == 0 {
				cnt = firstPage
			}
			var resp *protocol.KlineResp
			var e error
			if isIndex {
				resp, e = c.GetIndex(protocol.TypeKlineDay, code, start, cnt)
			} else {
				resp, e = c.GetKline(protocol.TypeKlineDay, code, start, cnt)
			}
			if e != nil {
				return e
			}
			if resp == nil || len(resp.List) == 0 {
				break
			}
			all = append(resp.List, all...)

			// Check if we have reached or passed maxDate
			oldest := resp.List[0].Time.Format("2006-01-02")
			for _, k := range resp.List {
				if d := k.Time.Format("2006-01-02"); d < oldest {
					oldest = d
				}
			}
			if oldest <= maxDate || len(resp.List) < int(cnt) {
				break
			}
			if int(start)+int(cnt) > math.MaxUint16 {
				break
			}
			start += cnt
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	return normalizeDailySlice(all), nil
}

func normalizeDailySlice(raw protocol.Klines) protocol.Klines {
	if len(raw) == 0 {
		return nil
	}
	cp := make(protocol.Klines, 0, len(raw))
	for _, k := range raw {
		if k != nil {
			cp = append(cp, k)
		}
	}
	sort.Slice(cp, func(i, j int) bool {
		return cp[i].Time.Before(cp[j].Time)
	})
	// Deduplicate by calendar date, keeping last occurrence
	out := make(protocol.Klines, 0, len(cp))
	seen := make(map[string]int, len(cp))
	for _, k := range cp {
		d := k.Time.Format("2006-01-02")
		if idx, ok := seen[d]; ok {
			out[idx] = k
		} else {
			seen[d] = len(out)
			out = append(out, k)
		}
	}
	stitchKlineLast(out)
	return out
}

func splitFinishedDaily(ks protocol.Klines, now time.Time) (finished, live protocol.Klines) {
	finished = make(protocol.Klines, 0, len(ks))
	for _, k := range ks {
		if k == nil {
			continue
		}
		d := k.Time.Format("2006-01-02")
		if isDailyBarFinished(d, now) {
			finished = append(finished, k)
		} else {
			live = append(live, k)
		}
	}
	return finished, live
}

func cloneKlines(src protocol.Klines) protocol.Klines {
	out := make(protocol.Klines, len(src))
	copy(out, src)
	return out
}

func mergeDailyLive(finished, live protocol.Klines) protocol.Klines {
	out := make(protocol.Klines, len(finished), len(finished)+len(live))
	copy(out, finished)
	if len(live) == 0 {
		return out
	}
	lastDate := ""
	if len(out) > 0 {
		lastDate = out[len(out)-1].Time.Format("2006-01-02")
	}
	for _, k := range live {
		if k == nil {
			continue
		}
		d := k.Time.Format("2006-01-02")
		if d == lastDate && len(out) > 0 {
			nk := *k
			if nk.Last == 0 && len(out) >= 2 {
				nk.Last = out[len(out)-2].Close
			}
			out[len(out)-1] = &nk
		} else if d > lastDate {
			nk := *k
			if nk.Last == 0 && len(out) > 0 {
				nk.Last = out[len(out)-1].Close
			}
			out = append(out, &nk)
			lastDate = d
		}
	}
	return out
}

func normalizeIntradaySlice(raw protocol.Klines) protocol.Klines {
	if len(raw) == 0 {
		return nil
	}
	cp := make(protocol.Klines, 0, len(raw))
	for _, k := range raw {
		if k != nil {
			cp = append(cp, k)
		}
	}
	sort.Slice(cp, func(i, j int) bool {
		return intradayWallUnix(cp[i].Time) < intradayWallUnix(cp[j].Time)
	})
	out := make(protocol.Klines, 0, len(cp))
	seen := make(map[int64]int, len(cp))
	for _, k := range cp {
		ts := intradayWallUnix(k.Time)
		if idx, ok := seen[ts]; ok {
			out[idx] = k
		} else {
			seen[ts] = len(out)
			out = append(out, k)
		}
	}
	stitchKlineLast(out)
	return out
}

// fetchIntradayBefore pages backward from max(0, offsetHint-20) until collecting at least
// want+1 unique bars strictly earlier than `before` (so the oldest returned bar has an accurate prevClose),
// or until TDX reaches end-of-history / protocol uint16 limit / page cap.
func (s *Service) fetchIntradayBefore(code string, isIndex bool, period string, before int64, offsetHint, want int) (protocol.Klines, bool, error) {
	kType, err := parsePeriodType(period)
	if err != nil {
		return nil, false, err
	}
	if want <= 0 {
		want = 600
	}

	const (
		pageSize = 800
		overlap  = 20
		maxPages = 10
	)
	start := offsetHint - overlap
	if start < 0 {
		start = 0
	}
	if start > math.MaxUint16 {
		return nil, false, nil
	}

	var raw protocol.Klines
	seenBefore := make(map[int64]struct{}, want+16)
	hitEnd := false

	err = s.pool.Do(func(c *tdx.Client) error {
		for page := 0; page < maxPages; page++ {
			if start > math.MaxUint16 {
				hitEnd = true
				break
			}
			var resp *protocol.KlineResp
			var e error
			if isIndex {
				resp, e = c.GetIndex(kType, code, uint16(start), uint16(pageSize))
			} else {
				resp, e = c.GetKline(kType, code, uint16(start), uint16(pageSize))
			}
			if e != nil {
				return e
			}
			if resp == nil || len(resp.List) == 0 {
				hitEnd = true
				break
			}
			for _, k := range resp.List {
				if k == nil {
					continue
				}
				ts := intradayWallUnix(k.Time)
				if ts < before {
					raw = append(raw, k)
					seenBefore[ts] = struct{}{}
				}
			}
			if len(resp.List) < pageSize {
				hitEnd = true
				break
			}
			if len(seenBefore) >= want+1 {
				break
			}
			start += len(resp.List)
		}
		return nil
	})
	if err != nil {
		return nil, false, err
	}

	filtered := normalizeIntradaySlice(raw)
	hasMore := len(filtered) > want
	if len(filtered) > want+1 {
		filtered = filtered[len(filtered)-(want+1):]
	}
	if hitEnd && len(filtered) <= want {
		hasMore = false
	}
	return filtered, hasMore, nil
}

func (s *Service) fetchRawKlines(code string, isIndex bool, period string, want int) (protocol.Klines, error) {
	kType, err := parsePeriodType(period)
	if err != nil {
		return nil, err
	}

	if want <= 0 {
		want = 600
	}
	if want > 2401 {
		want = 2401
	}

	var all protocol.Klines
	err = s.pool.Do(func(c *tdx.Client) error {
		const pageSize uint16 = 800
		for start := uint16(0); int(start) < want; start += pageSize {
			cnt := pageSize
			if remain := want - int(start); remain < int(cnt) {
				cnt = uint16(remain)
			}
			var resp *protocol.KlineResp
			var e error
			if isIndex {
				resp, e = c.GetIndex(kType, code, start, cnt)
			} else {
				resp, e = c.GetKline(kType, code, start, cnt)
			}
			if e != nil {
				return e
			}
			if resp == nil || len(resp.List) == 0 {
				break
			}
			all = append(resp.List, all...)
			if len(resp.List) < int(cnt) {
				break
			}
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	return all, nil
}

func parsePeriodType(period string) (uint8, error) {
	switch period {
	case "1m":
		return protocol.TypeKlineMinute, nil
	case "5m":
		return protocol.TypeKline5Minute, nil
	case "15m":
		return protocol.TypeKline15Minute, nil
	case "30m":
		return protocol.TypeKline30Minute, nil
	case "60m", "1h":
		return protocol.TypeKline60Minute, nil
	case "day", "1d":
		return protocol.TypeKlineDay, nil
	case "week", "1w":
		return protocol.TypeKlineWeek, nil
	case "month", "1M":
		return protocol.TypeKlineMonth, nil
	default:
		return 0, fmt.Errorf("unsupported period: %s", period)
	}
}

func (s *Service) applyAdjust(code string, ks protocol.Klines, adjust string, decimal int8, forceRefresh bool) (protocol.Klines, error) {
	if len(ks) == 0 {
		return ks, nil
	}
	gbbqList, err := s.getGbbq(code, forceRefresh)
	if err != nil {
		return nil, fmt.Errorf("fetch gbbq for %s: %w", adjust, err)
	}
	if len(gbbqList) == 0 {
		return ks, nil
	}
	return applyGbbqAdjust(ks, gbbqList, adjust, decimal), nil
}

type adjustEvent struct {
	date string
	m, c float64
}

// applyGbbqAdjust applies Tongdaxin-compatible affine QFQ/HFQ adjustment to raw daily klines,
// supporting both Category 1 (除权除息: cash dividend / bonus / rights) and Category 11 (扩缩股:
// ETF/stock splits & reverse splits), while preserving 3-decimal precision for ETFs.
func applyGbbqAdjust(ks protocol.Klines, gbbqList []*protocol.Gbbq, adjust string, decimal int8) protocol.Klines {
	if len(ks) == 0 || len(gbbqList) == 0 {
		return ks
	}
	sorted := make(protocol.Klines, len(ks))
	copy(sorted, ks)
	sort.Slice(sorted, func(i, j int) bool {
		return sorted[i].Time.Before(sorted[j].Time)
	})

	latestDate := sorted[len(sorted)-1].Time.Format("2006-01-02")
	evs := make([]adjustEvent, 0, len(gbbqList))
	for _, g := range gbbqList {
		if g == nil {
			continue
		}
		evDate := g.Time.Format("2006-01-02")
		if evDate > latestDate {
			// Future ex-day (announced but not yet effective)
			continue
		}
		switch g.Category {
		case 1:
			fenhong := math.Round(g.C1*10000) / 10000
			peigujia := math.Round(g.C2*10000) / 10000
			songzhuangu := math.Round(g.C3*10000) / 10000
			peigu := math.Round(g.C4*10000) / 10000
			m := (10 + songzhuangu + peigu) / 10
			c := (fenhong - peigu*peigujia) / 10
			if m <= 0 {
				m = 1
			}
			if m != 1 || c != 0 {
				evs = append(evs, adjustEvent{date: evDate, m: m, c: c})
			}
		case 11:
			// 扩缩股 / 基金拆分合并: C3 is split ratio (e.g. 3.0 for 1-for-3 split, 0.5 for 2-for-1 reverse split)
			if g.C3 > 0 && g.C3 != 1 {
				evs = append(evs, adjustEvent{date: evDate, m: g.C3, c: 0})
			}
		}
	}
	if len(evs) == 0 {
		return sorted
	}

	sort.SliceStable(evs, func(i, j int) bool {
		return evs[i].date < evs[j].date
	})

	// Compute QFQ affine factors (A, B) anchored at the latest bar (A=1, B=0)
	type affine struct{ a, b float64 }
	qfqFactors := make([]affine, len(sorted))
	a, b := 1.0, 0.0
	ei := len(evs) - 1
	for i := len(sorted) - 1; i >= 0; i-- {
		barDate := sorted[i].Time.Format("2006-01-02")
		for ei >= 0 && evs[ei].date > barDate {
			a = a / evs[ei].m
			b = b - a*evs[ei].c
			ei--
		}
		qfqFactors[i] = affine{a: a, b: b}
	}

	a0, b0 := qfqFactors[0].a, qfqFactors[0].b
	isHFQ := adjust == "hfq"
	out := make(protocol.Klines, len(sorted))
	for i, k := range sorted {
		mul, add := qfqFactors[i].a, qfqFactors[i].b
		if isHFQ {
			if a0 != 0 {
				mul = mul / a0
				add = (add - b0) / a0
			} else {
				mul, add = 1, 0
			}
		}
		nk := *k
		if k.Last != 0 {
			nk.Last = adjustPrice(k.Last, mul, add, decimal)
		}
		nk.Open = adjustPrice(k.Open, mul, add, decimal)
		nk.High = adjustPrice(k.High, mul, add, decimal)
		nk.Low = adjustPrice(k.Low, mul, add, decimal)
		nk.Close = adjustPrice(k.Close, mul, add, decimal)
		out[i] = &nk
	}
	return out
}

func adjustPrice(raw protocol.Price, mul, add float64, decimal int8) protocol.Price {
	yuan := mul*raw.Float64() + add
	if decimal >= 3 {
		return protocol.Price(math.Round(yuan * 1000))
	}
	return protocol.Price(math.Round(yuan*100) * 10)
}

func aggregateKlines(daily protocol.Klines, target string) protocol.Klines {
	if len(daily) == 0 {
		return daily
	}
	sort.Slice(daily, func(i, j int) bool {
		return daily[i].Time.Before(daily[j].Time)
	})

	out := make(protocol.Klines, 0, len(daily)/4+1)
	var cur *protocol.Kline
	var curBucket string

	for _, k := range daily {
		t := k.Time
		var bucket string
		if target == "week" {
			y, w := t.ISOWeek()
			bucket = fmt.Sprintf("%04d-W%02d", y, w)
		} else {
			bucket = t.Format("2006-01")
		}

		if cur == nil || bucket != curBucket {
			if cur != nil {
				out = append(out, cur)
			}
			cp := *k
			cur = &cp
			curBucket = bucket
			continue
		}
		if k.High > cur.High {
			cur.High = k.High
		}
		if k.Low < cur.Low {
			cur.Low = k.Low
		}
		cur.Close = k.Close
		cur.Time = k.Time
		cur.Volume += k.Volume
		cur.Amount += k.Amount
	}
	if cur != nil {
		out = append(out, cur)
	}
	return out
}

func roundPrice(val float64, decimals int8) float64 {
	if decimals < 2 {
		decimals = 2
	}
	if decimals > 4 {
		decimals = 4
	}
	p := math.Pow10(int(decimals))
	return math.Round(val*p) / p
}
