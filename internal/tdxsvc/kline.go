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
	Time      any     `json:"time"`      // "YYYY-MM-DD" for day/week/month, or int64 (CST wall-clock unix) for intraday
	Label     string  `json:"label"`     // Human-readable timestamp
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
	Bars    []KlineBar `json:"bars"`
}

var cstZone = time.FixedZone("CST", 8*3600)

func (s *Service) GetKline(rawCode, period, adjust string, limit int) (*KlineResponse, error) {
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
	isStock := protocol.IsStock(code)
	isIndex := protocol.IsIndex(code)
	isDailyOrAbove := period == "day" || period == "week" || period == "month"

	if adjust == "" {
		if isStock && isDailyOrAbove {
			adjust = "qfq"
		} else {
			adjust = "none"
		}
	}
	if !isStock || !isDailyOrAbove {
		adjust = "none"
	}
	if limit <= 0 {
		if isDailyOrAbove {
			limit = 1200
		} else {
			limit = 600
		}
	}

	var klines protocol.Klines

	if isDailyOrAbove && isStock && (adjust == "qfq" || adjust == "hfq") {
		// Fetch full daily history, apply exact affine QFQ/HFQ via Gbbq, then aggregate for week/month
		var rawResp *protocol.KlineResp
		err = s.pool.Do(func(c *tdx.Client) error {
			var e error
			rawResp, e = c.GetKlineDayAll(code)
			return e
		})
		if err != nil {
			return nil, fmt.Errorf("fetch day kline: %w", err)
		}
		klines = rawResp.List
		klines = s.applyAdjust(code, klines, adjust)
		if period == "week" {
			klines = aggregateKlines(klines, "week")
		} else if period == "month" {
			klines = aggregateKlines(klines, "month")
		}
	} else {
		klines, err = s.fetchRawKlines(code, isIndex, period, limit)
		if err != nil {
			return nil, err
		}
	}

	// Sort ascending and deduplicate
	sort.Slice(klines, func(i, j int) bool {
		return klines[i].Time.Before(klines[j].Time)
	})

	if limit > 0 && len(klines) > limit {
		klines = klines[len(klines)-limit:]
	}

	bars := make([]KlineBar, 0, len(klines))
	seen := make(map[string]int, len(klines))
	var prevClose float64

	for _, k := range klines {
		if k == nil {
			continue
		}
		tCST := k.Time.In(cstZone)
		var tVal any
		var key, label string
		if isDailyOrAbove {
			key = tCST.Format("2006-01-02")
			tVal = key
			label = key
		} else {
			// Shift CST wall clock into UTC unix timestamp so lightweight-charts displays China market hours
			wallUnix := time.Date(tCST.Year(), tCST.Month(), tCST.Day(), tCST.Hour(), tCST.Minute(), 0, 0, time.UTC).Unix()
			key = fmt.Sprintf("%d", wallUnix)
			tVal = wallUnix
			label = tCST.Format("2006-01-02 15:04")
		}

		o := roundPrice(k.Open.Float64(), entry.Decimal)
		h := roundPrice(k.High.Float64(), entry.Decimal)
		l := roundPrice(k.Low.Float64(), entry.Decimal)
		cl := roundPrice(k.Close.Float64(), entry.Decimal)

		pc := prevClose
		if pc == 0 && k.Last != 0 {
			pc = roundPrice(k.Last.Float64(), entry.Decimal)
		}
		var chg, chgPct float64
		if pc != 0 {
			chg = roundPrice(cl-pc, entry.Decimal)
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

	return &KlineResponse{
		Code:    code,
		Name:    entry.Name,
		Kind:    entry.Kind,
		Decimal: entry.Decimal,
		Period:  period,
		Adjust:  adjust,
		Count:   len(bars),
		Bars:    bars,
	}, nil
}

func (s *Service) fetchRawKlines(code string, isIndex bool, period string, limit int) (protocol.Klines, error) {
	kType, err := parsePeriodType(period)
	if err != nil {
		return nil, err
	}

	want := limit
	if want <= 0 {
		want = 800
	}
	if want > 2400 {
		want = 2400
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
			if len(resp.List) == 0 {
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

func (s *Service) applyAdjust(code string, ks protocol.Klines, adjust string) protocol.Klines {
	if len(ks) == 0 {
		return ks
	}
	gbbqList, err := s.getGbbq(code)
	if err != nil || len(gbbqList) == 0 {
		return ks
	}
	xrxds := make(protocol.XRXDs, 0, len(gbbqList))
	for _, g := range gbbqList {
		if g.IsXRXD() {
			xrxds = append(xrxds, g.XRXD())
		}
	}
	if len(xrxds) == 0 {
		return ks
	}
	factors := xrxds.Pre(ks).Factors()
	if adjust == "hfq" {
		return protocol.ApplyHFQ(ks, factors)
	}
	return protocol.ApplyQFQ(ks, factors)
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
		t := k.Time.In(cstZone)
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
