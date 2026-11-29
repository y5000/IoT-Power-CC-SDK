package main

import (
	"errors"
	"math"
	"sync"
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
	History   []bucket `json:"history"`
}

type sampler struct {
	mu           sync.Mutex
	values       snapshot
	history      []bucket
	stop         chan struct{}
	done         chan struct{}
	lastID       uint32
	hasID        bool
	sampleOffset uint64
	seq          uint64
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
	go s.capture(id, s.stop, s.done)
	return nil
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
	for {
		select {
		case <-stop:
			return
		default:
		}
		kind, frame, err := device.readNext()
		if err != nil {
			s.mu.Lock()
			s.values.Status = "采样错误: " + err.Error()
			s.mu.Unlock()
			return
		}
		if kind == 1 {
			s.accept(frame)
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
		}
		item.Voltage /= 100
		item.Current /= 100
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
