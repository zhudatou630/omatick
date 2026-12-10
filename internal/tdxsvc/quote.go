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
	ServerTime string       `json:"serverTime"`
	Bids       []OrderLevel `json:"bids"` // 买一 ~ 买五
	Asks       []OrderLevel `json:"asks"` // 卖一 ~ 卖五
	Trading    bool         `json:"trading"`
}

type MinutePoint struct {
	Time      int64   `json:"time"`      // CST wall-clock unix
	Label     string  `json:"label"`     // "HH:MM"
	Price     float64 `json:"price"`
	AvgPrice  float64 `json:"avgPrice"`  // VWAP 分时均价
	ChangePct float64 `json:"changePct"`
	Volume    int64   `json:"volume"`    // 手
	Amount    float64 `json:"amount"`    // 元
}

type MinuteResponse struct {
	Code      string        `json:"code"`
	Name      string        `json:"name"`
	Kind      string        `json:"kind"`
	Decimal   int8          `json:"decimal"`
	Date      string        `json:"date"`
	PrevClose float64       `json:"prevClose"`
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

	trading := IsTradingSession(time.Now())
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
					results = append(results, s.convertQuote(single, singleResp[0], trading))
				}
			}
			continue
		}
		for idx, q := range resp {
			c := batch[idx]
			results = append(results, s.convertQuote(c, q, trading))
		}
	}

	return results, nil
}

func (s *Service) convertQuote(code string, q *protocol.Quote, trading bool) *QuoteData {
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

	// If market hasn't opened yet or stock is suspended (price == 0), display prevClose
	displayPrice := price
	if displayPrice == 0 && prevClose > 0 {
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
	if protocol.IsIndex(code) {
		// TDX index quotes do not have meaningful buy/sell outer/inner volume
		outerDisc = 0
		insideDish = 0
	}

	return &QuoteData{
		Code:       code,
		Number:     q.Code,
		Exchange:   strings.ToLower(q.Exchange.String()),
		Name:       name,
		Kind:       entry.Kind,
		Decimal:    dec,
		Price:      displayPrice,
		PrevClose:  prevClose,
		Open:       open,
		High:       high,
		Low:        low,
		Change:     chg,
		ChangePct:  chgPct,
		Amplitude:  amp,
		Volume:     q.Kline.Volume,
		Amount:     math.Round(q.Kline.Amount.Float64()*100) / 100,
		Turnover:   turnover,
		Intuition:  q.Intuition,
		OuterDisc:  outerDisc,
		InsideDish: insideDish,
		ServerTime: formatServerTime(q.ServerTime),
		Bids:       bids,
		Asks:       asks,
		Trading:    trading,
	}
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

	if len(ks) == 0 {
		return &MinuteResponse{
			Code:    code,
			Name:    entry.Name,
			Kind:    entry.Kind,
			Decimal: dec,
			Points:  []MinutePoint{},
		}, nil
	}

	latestDate := ks[len(ks)-1].Time.In(cstZone).Format("2006-01-02")

	// Determine previous close: prefer live quote's PrevClose, else last bar before latestDate
	var prevClose float64
	if q, qErr := s.GetQuote(code); qErr == nil && q.PrevClose > 0 {
		prevClose = q.PrevClose
	}
	if prevClose == 0 {
		for i := len(ks) - 1; i >= 0; i-- {
			if ks[i].Time.In(cstZone).Format("2006-01-02") != latestDate {
				prevClose = roundPrice(ks[i].Close.Float64(), dec)
				break
			}
		}
	}

	points := make([]MinutePoint, 0, 242)
	var cumAmt float64
	var cumVol int64
	var sumPrice float64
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
