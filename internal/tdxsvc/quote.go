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

type OrderLevel struct {
	Price  float64 `json:"price"`
	Volume int     `json:"volume"` // 手
}

type QuoteData struct {
	Code       string       `json:"code"`
	Number     string       `json:"number"`
	Exchange   string       `json:"exchange"`
	Name       string       `json:"name"`
	Kind       string       `json:"kind"`
	Decimal    int8         `json:"decimal"`
	Price      float64      `json:"price"`
	PrevClose  float64      `json:"prevClose"`
	Open       float64      `json:"open"`
	High       float64      `json:"high"`
	Low        float64      `json:"low"`
	Change     float64      `json:"change"`
	ChangePct  float64      `json:"changePct"`
	Amplitude  float64      `json:"amplitude"`
	Volume     int64        `json:"volume"`     // 手
	Amount     float64      `json:"amount"`     // 元
	Turnover   float64      `json:"turnover"`   // 换手率 %
	Intuition  int          `json:"intuition"`  // 现手
	OuterDisc  int          `json:"outerDisc"`  // 外盘
	InsideDish int          `json:"insideDish"` // 内盘
	ServerTime       string       `json:"serverTime"`
	Bids             []OrderLevel `json:"bids"` // 买一 ~ 买五
	Asks             []OrderLevel `json:"asks"` // 卖一 ~ 卖五
	Trading          bool         `json:"trading"`
	Auction          bool         `json:"auction,omitempty"`
	AuctionMatch     int          `json:"auctionMatch,omitempty"`     // 集合竞价匹配量（手）
	AuctionUnmatched int          `json:"auctionUnmatched,omitempty"` // 集合竞价未匹配量（手）
	AuctionSide      string       `json:"auctionSide,omitempty"`      // buy | sell
}

type MinutePoint struct {
	Time      int64   `json:"time"`                // CST wall-clock unix
	Label     string  `json:"label"`               // "HH:MM" or "HH:MM:SS"
	Price     float64 `json:"price"`
	AvgPrice  float64 `json:"avgPrice"`            // VWAP 分时均价
	ChangePct float64 `json:"changePct"`
	Volume    int64   `json:"volume"`              // 手（竞价阶段为匹配量）
	Amount    float64 `json:"amount"`              // 元
	Unmatched int64   `json:"unmatched,omitempty"` // 集合竞价未匹配量（手）
	Side      string  `json:"side,omitempty"`      // buy | sell
	Auction   bool    `json:"auction,omitempty"`   // 是否集合竞价点
}

type MinuteResponse struct {
	Code      string        `json:"code"`
	Name      string        `json:"name"`
	Kind      string        `json:"kind"`
	Decimal   int8          `json:"decimal"`
	Date      string        `json:"date"`
	PrevClose float64       `json:"prevClose"`
	Auction   bool          `json:"auction,omitempty"` // 当前分时图处于集合竞价视图
	Points    []MinutePoint `json:"points"`
}

type TradeItem struct {
	Time   string  `json:"time"`
	Price  float64 `json:"price"`
	Volume int     `json:"volume"` // 手
	Side   string  `json:"side"`   // buy, sell, neutral
}

type TradesResponse struct {
	Code    string      `json:"code"`
	Name    string      `json:"name"`
	Decimal int8        `json:"decimal"`
	Trades  []TradeItem `json:"trades"`
}

func IsTradingSession(now time.Time) bool {
	t := now.In(cstZone)
	wd := t.Weekday()
	if wd == time.Saturday || wd == time.Sunday {
		return false
	}
	mins := t.Hour()*60 + t.Minute()
	// 09:15 - 11:35 or 12:55 - 15:05
	return (mins >= 9*60+15 && mins <= 11*60+35) || (mins >= 12*60+55 && mins <= 15*60+5)
}

// isAuctionTimeWindow returns true during A-share call auction windows:
// 09:15:00-09:25:30 (opening auction) or 14:57:00-15:00:30 (closing auction).
func isAuctionTimeWindow(now time.Time) bool {
	t := now.In(cstZone)
	wd := t.Weekday()
	if wd == time.Saturday || wd == time.Sunday {
		return false
	}
	secs := t.Hour()*3600 + t.Minute()*60 + t.Second()
	return (secs >= 9*3600+15*60 && secs <= 9*3600+25*60+30) ||
		(secs >= 14*3600+57*60 && secs <= 15*3600+30)
}

// isPreContinuousWindow returns true on weekdays between 09:15:00 and 09:30:30 CST,
// when continuous minute bars have not yet started (opening auction + 09:25-09:30 wait).
func isPreContinuousWindow(now time.Time) bool {
	t := now.In(cstZone)
	wd := t.Weekday()
	if wd == time.Saturday || wd == time.Sunday {
		return false
	}
	secs := t.Hour()*3600 + t.Minute()*60 + t.Second()
	return secs >= 9*3600+15*60 && secs <= 9*3600+30*60+30
}

func (s *Service) GetQuote(rawCode string) (*QuoteData, error) {
	code, err := s.NormalizeCode(rawCode)
	if err != nil {
		return nil, err
	}
	list, err := s.GetQuotes([]string{code})
	if err != nil {
		return nil, err
	}
	if len(list) == 0 {
		return nil, fmt.Errorf("quote not found: %s", code)
	}
	return list[0], nil
}

func (s *Service) GetQuotes(rawCodes []string) ([]*QuoteData, error) {
	if len(rawCodes) == 0 {
		return []*QuoteData{}, nil
	}
	norm := make([]string, 0, len(rawCodes))
	seen := make(map[string]bool, len(rawCodes))
	for _, rc := range rawCodes {
		c, err := s.NormalizeCode(rc)
		if err != nil || seen[c] {
			continue
		}
		seen[c] = true
		norm = append(norm, c)
	}
	if len(norm) == 0 {
		return []*QuoteData{}, nil
	}

	now := time.Now()
	trading := IsTradingSession(now)
	results := make([]*QuoteData, 0, len(norm))

	const batchSize = 50
	for i := 0; i < len(norm); i += batchSize {
		end := i + batchSize
		if end > len(norm) {
			end = len(norm)
		}
		batch := norm[i:end]

		var resp protocol.QuotesResp
		err := s.pool.Do(func(c *tdx.Client) error {
			var e error
			resp, e = c.GetQuote(batch...)
			return e
		})
		if err != nil {
			// Fallback to individual fetch so one invalid symbol does not break the batch
			for _, single := range batch {
				var singleResp protocol.QuotesResp
				e := s.pool.Do(func(c *tdx.Client) error {
					var err2 error
					singleResp, err2 = c.GetQuote(single)
					return err2
				})
				if e == nil && len(singleResp) > 0 {
					results = append(results, s.convertQuote(single, singleResp[0], trading, now))
				}
			}
			continue
		}
		for idx, q := range resp {
			c := batch[idx]
			results = append(results, s.convertQuote(c, q, trading, now))
		}
	}

	return results, nil
}

func (s *Service) convertQuote(code string, q *protocol.Quote, trading bool, now time.Time) *QuoteData {
	entry, _ := s.Lookup(code)
	dec := entry.Decimal
	if dec < 2 {
		dec = 2
	}

	price := roundPrice(q.Kline.Close.Float64(), dec)
	prevClose := roundPrice(q.Kline.Last.Float64(), dec)
	open := roundPrice(q.Kline.Open.Float64(), dec)
	high := roundPrice(q.Kline.High.Float64(), dec)
	low := roundPrice(q.Kline.Low.Float64(), dec)

	bids := make([]OrderLevel, 0, 5)
	asks := make([]OrderLevel, 0, 5)
	for i := 0; i < 5; i++ {
		if i < len(q.BuyLevel) {
			bids = append(bids, OrderLevel{
				Price:  roundPrice(q.BuyLevel[i].Price.Float64(), dec),
				Volume: q.BuyLevel[i].Number,
			})
		}
		if i < len(q.SellLevel) {
			asks = append(asks, OrderLevel{
				Price:  roundPrice(q.SellLevel[i].Price.Float64(), dec),
				Volume: q.SellLevel[i].Number,
			})
		}
	}

	isIndex := protocol.IsIndex(code)
	displayPrice := price
	auction, auctionPrice, auctionMatch, auctionUnmatched, auctionSide := detectAuctionFromBook(
		isIndex, price, bids, asks, now,
	)
	if auction {
		displayPrice = auctionPrice
	} else if displayPrice == 0 && prevClose > 0 {
		// If market hasn't opened yet or stock is suspended (price == 0), display prevClose
		displayPrice = prevClose
	}

	var chg, chgPct, amp float64
	if prevClose > 0 && displayPrice > 0 {
		chg = roundPrice(displayPrice-prevClose, dec)
		chgPct = math.Round((displayPrice-prevClose)/prevClose*10000) / 100
		if high > 0 && low > 0 {
			amp = math.Round((high-low)/prevClose*10000) / 100
		}
	}

	var turnover float64
	if protocol.IsStock(code) && q.Kline.Volume > 0 {
		if floatShares := s.getLatestFloatShares(code); floatShares > 0 {
			// Volume is in lots (手 = 100 shares)
			turnover = math.Round((float64(q.Kline.Volume*100)/float64(floatShares))*10000) / 100
		}
	}

	name := entry.Name
	if name == "" {
		name = strings.ToUpper(code)
	}

	outerDisc := q.OuterDisc
	insideDish := q.InsideDish
	if isIndex {
		// TDX index quotes do not have meaningful buy/sell outer/inner volume
		outerDisc = 0
		insideDish = 0
	}

	return &QuoteData{
		Code:             code,
		Number:           q.Code,
		Exchange:         strings.ToLower(q.Exchange.String()),
		Name:             name,
		Kind:             entry.Kind,
		Decimal:          dec,
		Price:            displayPrice,
		PrevClose:        prevClose,
		Open:             open,
		High:             high,
		Low:              low,
		Change:           chg,
		ChangePct:        chgPct,
		Amplitude:        amp,
		Volume:           q.Kline.Volume,
		Amount:           math.Round(q.Kline.Amount.Float64()*100) / 100,
		Turnover:         turnover,
		Intuition:        q.Intuition,
		OuterDisc:        outerDisc,
		InsideDish:       insideDish,
		ServerTime:       formatServerTime(q.ServerTime),
		Bids:             bids,
		Asks:             asks,
		Trading:          trading,
		Auction:          auction,
		AuctionMatch:     auctionMatch,
		AuctionUnmatched: auctionUnmatched,
		AuctionSide:      auctionSide,
	}
}

// detectAuctionFromBook extracts the call auction virtual matching price and volumes from TDX Level-1 book.
// During A-share opening auction (09:15-09:25, price==0) and closing auction (14:57-15:00),
// TDX sets bids[0].Price == asks[0].Price > 0 (virtual match price), bids[0].Volume == matched lots,
// and bids[1].Price == 0 && asks[1].Price == 0 (their volumes hold unmatched lots).
func detectAuctionFromBook(
	isIndex bool,
	price float64,
	bids, asks []OrderLevel,
	now time.Time,
) (auction bool, matchPrice float64, matchVol int, unmatchedVol int, side string) {
	if isIndex || len(bids) < 2 || len(asks) < 2 {
		return false, 0, 0, 0, ""
	}
	if bids[0].Price <= 0 || bids[0].Price != asks[0].Price {
		return false, 0, 0, 0, ""
	}
	if bids[1].Price != 0 || asks[1].Price != 0 {
		return false, 0, 0, 0, ""
	}
	if price != 0 && !isAuctionTimeWindow(now) {
		return false, 0, 0, 0, ""
	}

	auction = true
	matchPrice = bids[0].Price
	matchVol = bids[0].Volume
	if bids[1].Volume > 0 && asks[1].Volume == 0 {
		unmatchedVol = bids[1].Volume
		side = "buy"
	} else if asks[1].Volume > 0 && bids[1].Volume == 0 {
		unmatchedVol = asks[1].Volume
		side = "sell"
	} else if bids[1].Volume > asks[1].Volume {
		unmatchedVol = bids[1].Volume - asks[1].Volume
		side = "buy"
	} else if asks[1].Volume > bids[1].Volume {
		unmatchedVol = asks[1].Volume - bids[1].Volume
		side = "sell"
	}
	return auction, matchPrice, matchVol, unmatchedVol, side
}

func formatServerTime(raw string) string {
	s := strings.TrimSpace(raw)
	if len(s) == 7 {
		s = "0" + s
	}
	if len(s) >= 6 {
		hh, mm, ss := s[0:2], s[2:4], s[4:6]
		if hh >= "00" && hh <= "23" && mm >= "00" && mm <= "59" && ss >= "00" && ss <= "59" {
			return fmt.Sprintf("%s:%s:%s", hh, mm, ss)
		}
	}
	return time.Now().In(cstZone).Format("15:04:05")
}

func (s *Service) GetMinute(rawCode string) (*MinuteResponse, error) {
	code, err := s.NormalizeCode(rawCode)
	if err != nil {
		return nil, err
	}
	entry, _ := s.Lookup(code)
	dec := entry.Decimal
	if dec < 2 {
		dec = 2
	}
	isIndex := protocol.IsIndex(code)

	var resp *protocol.KlineResp
	err = s.pool.Do(func(c *tdx.Client) error {
		var e error
		if isIndex {
			resp, e = c.GetIndexMinute(code, 0, 260)
		} else {
			resp, e = c.GetKlineMinute(code, 0, 260)
		}
		return e
	})
	if err != nil {
		return nil, fmt.Errorf("fetch minute kline: %w", err)
	}

	ks := resp.List
	sort.Slice(ks, func(i, j int) bool {
		return ks[i].Time.Before(ks[j].Time)
	})

	latestDate := ""
	if len(ks) > 0 {
		latestDate = ks[len(ks)-1].Time.In(cstZone).Format("2006-01-02")
	}

	// Determine previous close: prefer live quote's PrevClose, else last bar before latestDate
	var liveQuote *QuoteData
	var prevClose float64
	if q, qErr := s.GetQuote(code); qErr == nil {
		liveQuote = q
		if q.PrevClose > 0 {
			prevClose = q.PrevClose
		}
	}
	if prevClose == 0 && latestDate != "" {
		for i := len(ks) - 1; i >= 0; i-- {
			if ks[i].Time.In(cstZone).Format("2006-01-02") != latestDate {
				prevClose = roundPrice(ks[i].Close.Float64(), dec)
				break
			}
		}
	}

	now := time.Now()
	nowCST := now.In(cstZone)
	today := nowCST.Format("2006-01-02")

	// During opening call auction & pre-open wait (09:15-09:30), continuous minute bars haven't
	// started yet (TDX only has 0 or 1 placeholder 09:31 bar with volume 0). Serve the live
	// second-by-second call auction curve instead.
	if !isIndex && isPreContinuousWindow(now) &&
		(latestDate == today || (liveQuote != nil && liveQuote.Auction)) &&
		!hasContinuousMinuteBars(ks, today, nowCST) {
		if pts := s.fetchCallAuctionPoints(code, today, dec, prevClose); len(pts) > 0 {
			if prevClose == 0 {
				prevClose = pts[0].Price
			}
			return &MinuteResponse{
				Code:      code,
				Name:      entry.Name,
				Kind:      entry.Kind,
				Decimal:   dec,
				Date:      today,
				PrevClose: prevClose,
				Auction:   true,
				Points:    pts,
			}, nil
		}
	}

	if len(ks) == 0 {
		return &MinuteResponse{
			Code:      code,
			Name:      entry.Name,
			Kind:      entry.Kind,
			Decimal:   dec,
			PrevClose: prevClose,
			Points:    []MinutePoint{},
		}, nil
	}

	points := make([]MinutePoint, 0, 242)
	var cumAmt float64
	var cumVol int64
	var sumPrice float64
	var firstOpen float64
	var firstDate time.Time
	seen := make(map[int64]int, 245)

	for _, k := range ks {
		tCST := k.Time.In(cstZone)
		if tCST.Format("2006-01-02") != latestDate {
			continue
		}
		p := roundPrice(k.Close.Float64(), dec)
		if p <= 0 {
			continue
		}
		if firstOpen == 0 && tCST.Hour() == 9 && tCST.Minute() == 31 {
			if op := roundPrice(k.Open.Float64(), dec); op > 0 {
				firstOpen = op
				firstDate = tCST
			}
		}
		amt := k.Amount.Float64()
		vol := k.Volume
		cumAmt += amt
		cumVol += vol
		sumPrice += p

		var avg float64
		if !isIndex && cumVol > 0 && cumAmt > 0 {
			// Volume is in hands (100 shares/units per hand)
			candidate := cumAmt / float64(cumVol*100)
			if candidate > p*0.5 && candidate < p*2.0 {
				avg = roundPrice(candidate, dec)
			}
		}
		if avg == 0 {
			avg = roundPrice(sumPrice/float64(len(points)+1), dec)
		}

		var chgPct float64
		if prevClose > 0 {
			chgPct = math.Round((p-prevClose)/prevClose*10000) / 100
		}

		wallUnix := time.Date(tCST.Year(), tCST.Month(), tCST.Day(), tCST.Hour(), tCST.Minute(), 0, 0, time.UTC).Unix()
		pt := MinutePoint{
			Time:      wallUnix,
			Label:     tCST.Format("15:04"),
			Price:     p,
			AvgPrice:  avg,
			ChangePct: chgPct,
			Volume:    vol,
			Amount:    math.Round(amt*100) / 100,
		}
		if idx, ok := seen[wallUnix]; ok {
			points[idx] = pt
		} else {
			seen[wallUnix] = len(points)
			points = append(points, pt)
		}
	}

	if prevClose == 0 && len(points) > 0 {
		prevClose = points[0].Price
	}

	// Prepend 09:30 opening point when TDX starts bars at 09:31 so the minute curve anchors cleanly at market open
	if firstOpen > 0 && len(points) > 0 && points[0].Label == "09:31" {
		openUnix := time.Date(firstDate.Year(), firstDate.Month(), firstDate.Day(), 9, 30, 0, 0, time.UTC).Unix()
		var openChgPct float64
		if prevClose > 0 {
			openChgPct = math.Round((firstOpen-prevClose)/prevClose*10000) / 100
		}
		openPt := MinutePoint{
			Time:      openUnix,
			Label:     "09:30",
			Price:     firstOpen,
			AvgPrice:  firstOpen,
			ChangePct: openChgPct,
			Volume:    0,
			Amount:    0,
		}
		points = append([]MinutePoint{openPt}, points...)
	}

	return &MinuteResponse{
		Code:      code,
		Name:      entry.Name,
		Kind:      entry.Kind,
		Decimal:   dec,
		Date:      latestDate,
		PrevClose: prevClose,
		Points:    points,
	}, nil
}

// hasContinuousMinuteBars reports whether ks already contains real continuous-trading
// minute bars for today (as opposed to TDX's single 09:31 zero-volume placeholder bar before 09:30).
func hasContinuousMinuteBars(ks protocol.Klines, today string, nowCST time.Time) bool {
	count := 0
	var singleVol int64
	for _, k := range ks {
		if k == nil {
			continue
		}
		if k.Time.In(cstZone).Format("2006-01-02") == today {
			count++
			singleVol = k.Volume
		}
	}
	if count >= 2 {
		return true
	}
	if count == 1 && singleVol > 0 && nowCST.Hour()*60+nowCST.Minute() >= 9*60+30 {
		return true
	}
	return false
}

func (s *Service) fetchCallAuctionPoints(code, today string, dec int8, prevClose float64) []MinutePoint {
	var resp *protocol.CallAuctionResp
	err := s.pool.Do(func(c *tdx.Client) error {
		var e error
		resp, e = c.GetCallAuction(code)
		return e
	})
	if err != nil || resp == nil || len(resp.List) == 0 {
		return nil
	}
	return buildCallAuctionPoints(resp.List, today, dec, prevClose)
}

func buildCallAuctionPoints(list []*protocol.CallAuction, today string, dec int8, prevClose float64) []MinutePoint {
	if len(list) == 0 {
		return nil
	}
	var year, month, day int
	if _, err := fmt.Sscanf(today, "%d-%d-%d", &year, &month, &day); err != nil {
		t := time.Now().In(cstZone)
		year, month, day = t.Year(), int(t.Month()), t.Day()
	}

	points := make([]MinutePoint, 0, len(list))
	seen := make(map[int64]int, len(list))

	for _, a := range list {
		if a == nil {
			continue
		}
		hh, mm, ss := a.Time.Hour(), a.Time.Minute(), a.Time.Second()
		secs := hh*3600 + mm*60 + ss
		// Keep morning opening call auction window (09:15:00 - 09:26:00)
		if secs < 9*3600+15*60 || secs > 9*3600+26*60 {
			continue
		}
		p := roundPrice(a.Price.Float64(), dec)
		if p <= 0 {
			continue
		}

		var chgPct float64
		if prevClose > 0 {
			chgPct = math.Round((p-prevClose)/prevClose*10000) / 100
		}

		side := ""
		if a.Unmatched > 0 {
			if a.Flag > 0 {
				side = "buy"
			} else if a.Flag < 0 {
				side = "sell"
			}
		}

		wallUnix := time.Date(year, time.Month(month), day, hh, mm, ss, 0, time.UTC).Unix()
		pt := MinutePoint{
			Time:      wallUnix,
			Label:     fmt.Sprintf("%02d:%02d:%02d", hh, mm, ss),
			Price:     p,
			AvgPrice:  0,
			ChangePct: chgPct,
			Volume:    a.Match,
			Unmatched: a.Unmatched,
			Side:      side,
			Auction:   true,
		}
		if idx, ok := seen[wallUnix]; ok {
			points[idx] = pt
		} else {
			seen[wallUnix] = len(points)
			points = append(points, pt)
		}
	}

	sort.Slice(points, func(i, j int) bool {
		return points[i].Time < points[j].Time
	})
	return points
}

func (s *Service) GetTrades(rawCode string, count int) (*TradesResponse, error) {
	code, err := s.NormalizeCode(rawCode)
	if err != nil {
		return nil, err
	}
	entry, _ := s.Lookup(code)
	dec := entry.Decimal
	if dec < 2 {
		dec = 2
	}
	if count <= 0 || count > 200 {
		count = 60
	}

	var resp *protocol.TradeResp
	err = s.pool.Do(func(c *tdx.Client) error {
		var e error
		resp, e = c.GetMinuteTrade(code, 0, uint16(count))
		return e
	})
	if err != nil {
		return nil, fmt.Errorf("fetch trades: %w", err)
	}

	items := make([]TradeItem, 0, len(resp.List))
	// Show newest trades first
	for i := len(resp.List) - 1; i >= 0; i-- {
		tr := resp.List[i]
		side := "neutral"
		if tr.IsBuy() {
			side = "buy"
		} else if tr.IsSell() {
			side = "sell"
		}
		items = append(items, TradeItem{
			Time:   tr.Time.In(cstZone).Format("15:04"),
			Price:  roundPrice(tr.Price.Float64(), dec),
			Volume: tr.Volume,
			Side:   side,
		})
	}

	return &TradesResponse{
		Code:    code,
		Name:    entry.Name,
		Decimal: dec,
		Trades:  items,
	}, nil
}
