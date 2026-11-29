package main

import (
	"errors"
	"math"
	"sync"
	"time"
)

type bucket struct {
	Seq        uint64  `json:"seq"`
	Time       float64 `json:"time"`
	Voltage    float64 `json:"voltage"`
	VoltageMin float64 `json:"voltageMin"`
	VoltageMax float64 `json:"voltageMax"`
	Current    float64 `json:"current"`
	CurrentMin float64 `json:"currentMin"`
	CurrentMax float64 `json:"currentMax"`
	Power      float64 `json:"power"`
}

type snapshot struct {
	Session   uint64   `json:"session"`
	Running   bool     `json:"running"`
	Device    string   `json:"device"`
	Status    string   `json:"status"`
	Voltage   float64  `json:"voltage"`
	Current   float64  `json:"current"`
	Power     float64  `json:"power"`
	Packets   uint64   `json:"packets"`
	Missing   uint64   `json:"missing"`
	Duplicate uint64   `json:"duplicate"`
	Reverse   uint64   `json:"reverse"`
	Pps       ppsInfo  `json:"pps"`
	History   []bucket `json:"history"`
}

type sampler struct {
	mu           sync.Mutex
	values       snapshot
	history      []bucket
	stop         chan struct{}
	done         chan struct{}
	control      chan controlRequest
	lastID       uint32
	hasID        bool
	sampleOffset uint64
	seq          uint64
}

type controlRequest struct {
	kind             string
	voltage, current uint16
	on               bool
	reply            chan error
}

func newSampler() *sampler { return &sampler{values: snapshot{Status: "等待连接"}} }

func (s *sampler) start(id string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.done != nil {
		return errors.New("请先断开当前设备")
	}
	s.values = snapshot{Session: s.values.Session + 1, Running: true, Device: id, Status: "正在连接 " + id}
	s.history = nil
	s.lastID, s.hasID, s.sampleOffset, s.seq = 0, false, 0, 0
	s.stop, s.done = make(chan struct{}), make(chan struct{})
	s.control = make(chan controlRequest)
	go s.capture(id, s.stop, s.done)
	return nil
}

func (s *sampler) command(req controlRequest) error {
	s.mu.Lock()
	channel := s.control
	state := s.values
	s.mu.Unlock()
	if channel == nil || !state.Running || state.Packets == 0 || (req.kind != "query" && !state.Pps.Known) {
		return errors.New("需先连接并取得有效采样与 PD 状态")
	}
	if req.kind == "pps" {
		p := state.Pps
		if !p.On || !p.Supported || req.voltage < p.MinVoltageMv || req.voltage > p.MaxVoltageMv || req.current < p.MinCurrentMa || req.current > p.MaxCurrentMa {
			return errors.New("PPS 未开启或设定超出设备回报范围")
		}
	}
	req.reply = make(chan error, 1)
	select {
	case channel <- req:
	case <-time.After(3 * time.Second):
		return errors.New("设备控制忙")
	}
	select {
	case err := <-req.reply:
		return err
	case <-time.After(3 * time.Second):
		return errors.New("设备控制超时")
	}
}

func (s *sampler) disconnect() {
	s.mu.Lock()
	done := s.done
	if done != nil {
		select {
		case <-s.stop:
		default:
			close(s.stop)
		}
	}
	s.mu.Unlock()
	if done != nil {
		<-done
	}
}

func (s *sampler) capture(id string, stop <-chan struct{}, done chan struct{}) {
	defer func() {
		s.mu.Lock()
		s.values.Running = false
		if s.values.Status == "正在采集 "+id || s.values.Status == "正在连接 "+id {
			s.values.Status = "已断开 " + id
		}
		s.done = nil
		s.stop = nil
		s.control = nil
		s.mu.Unlock()
		close(done)
	}()
	device, err := openDevice(id)
	if err != nil {
		s.mu.Lock()
		s.values.Status = "连接失败: " + err.Error()
		s.mu.Unlock()
		return
	}
	defer device.close()
	s.mu.Lock()
	s.values.Status = "正在采集 " + id
	s.mu.Unlock()
	ppsQueried := false
	pendingSetReply := false
	openedAt, lastQuery, retries := time.Now(), time.Now(), 0
	for {
		select {
		case <-stop:
			return
		case request := <-s.control:
			var err error
			switch request.kind {
			case "query":
				err = device.queryPps()
			case "pps":
				err = device.setPps(request.voltage, request.current)
				if err == nil {
					pendingSetReply = true
				}
			case "pd":
				err = device.setPd(request.on)
				if err == nil {
					pendingSetReply = true
				}
			default:
				err = errors.New("未知设备命令")
			}
			request.reply <- err
		default:
		}
		kind, frame, err := device.readNext()
		if err != nil {
			s.mu.Lock()
			s.values.Status = "采样错误: " + err.Error()
			s.mu.Unlock()
			return
		}
		if kind == 0 {
			s.mu.Lock()
			packets := s.values.Packets
			s.mu.Unlock()
			if packets == 0 && time.Since(lastQuery) > 3*time.Second {
				_ = device.queryStatus()
				lastQuery = time.Now()
			}
			if packets == 0 && time.Since(openedAt) > 9*time.Second {
				if retries >= 2 {
					s.mu.Lock()
					s.values.Status = "USB 已连接，但重连两次后仍无采样"
					s.mu.Unlock()
					return
				}
				retries++
				s.mu.Lock()
				s.values.Status = "无采样，自动重连"
				s.mu.Unlock()
				device.close()
				device, err = openDevice(id)
				if err != nil {
					s.mu.Lock()
					s.values.Status = "重连失败: " + err.Error()
					s.mu.Unlock()
					return
				}
				ppsQueried, pendingSetReply = false, false
				openedAt, lastQuery = time.Now(), time.Now()
			}
			continue
		}
		if kind == 1 {
			s.accept(frame)
		}
		if kind == 4 && !ppsQueried {
			if err := device.queryPps(); err != nil {
				s.mu.Lock()
				s.values.Status = "PPS 查询失败: " + err.Error()
				s.mu.Unlock()
			}
			ppsQueried = true
		}
		if kind == 8 {
			s.mu.Lock()
			s.values.Pps = device.parser.pps
			s.mu.Unlock()
		}
		if kind == 6 {
			s.mu.Lock()
			s.values.Status = "设备已回复设置命令，请核对 CC 屏幕及实测电压"
			s.mu.Unlock()
			if pendingSetReply {
				_ = device.queryPps()
				pendingSetReply = false
			}
		}
	}
}

func (s *sampler) accept(frame *sampleFrame) {
	s.mu.Lock()
	defer s.mu.Unlock()
	var gap uint64
	if s.hasID {
		delta := frame.id - s.lastID // uint32 wrap is intentional
		if delta == 0 {
			s.values.Duplicate++
		} else if delta < 0x80000000 {
			gap = uint64(delta - 1)
		} else {
			s.values.Reverse++
		}
	}
	s.lastID, s.hasID = frame.id, true
	s.values.Missing += gap
	if gap > 1000 {
		gap = 1000
	} // Bound chart gap from corrupt IDs.
	s.sampleOffset += gap * samplesPerFrame
	var voltageSum, currentSum, powerSum float64
	for b := 0; b < 8; b++ {
		item := bucket{Seq: s.seq, Time: float64(s.sampleOffset+uint64(b*100+50)) / 10000,
			VoltageMin: math.Inf(1), CurrentMin: math.Inf(1), VoltageMax: math.Inf(-1), CurrentMax: math.Inf(-1)}
		s.seq++
		for i := b * 100; i < (b+1)*100; i++ {
			v, c := frame.voltage[i], frame.current[i]
			item.Voltage += v
			item.Current += c
			item.VoltageMin = math.Min(item.VoltageMin, v)
			item.VoltageMax = math.Max(item.VoltageMax, v)
			item.CurrentMin = math.Min(item.CurrentMin, c)
			item.CurrentMax = math.Max(item.CurrentMax, c)
			powerSum += v * c
			item.Power += v * c
		}
		item.Voltage /= 100
		item.Current /= 100
		item.Power /= 100
		voltageSum += item.Voltage * 100
		currentSum += item.Current * 100
		s.history = append(s.history, item)
	}
	s.sampleOffset += samplesPerFrame
	if len(s.history) > 6200 {
		s.history = append([]bucket(nil), s.history[len(s.history)-6200:]...)
	}
	s.values.Voltage, s.values.Current, s.values.Power = voltageSum/800, currentSum/800, powerSum/800
	s.values.Packets++
}

func (s *sampler) read(session, since uint64) snapshot {
	s.mu.Lock()
	defer s.mu.Unlock()
	result := s.values
	result.History = []bucket{}
	if session != result.Session || since == 0 {
		result.History = append(result.History, s.history...)
	} else {
		for _, item := range s.history {
			if item.Seq >= since {
				result.History = append(result.History, item)
			}
		}
	}
	return result
}
