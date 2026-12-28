package session

import (
	"errors"
	"slices"
	"strings"
	"time"

	"github.com/planckdotgg/planck/pkg/audio"
	"github.com/planckdotgg/planck/pkg/input"
	"github.com/planckdotgg/planck/pkg/transport"
	"github.com/planckdotgg/planck/pkg/wire"
)

func (h *Host) onInput(from *transport.Session, in wire.Input) {
	recv := transport.Mono()
	if h.inputTrace != nil {
		defer h.traceInput(in, recv)
	}
	ev, err := fromWire(in)
	if err != nil {
		h.inputErr.Add(1)
		return
	}
	h.inputs.Add(1)
	h.lastInput.Store(h.now())
	if h.cfg.OnInput != nil {
		// A reliable snapshot can arrive on the control goroutine while
		// OnInput is blocked. Don't let it inject this key ahead of the
		// callback or carry a pending press across a takeover.
		if h.inject != nil && ev.Type == input.TypeKey && from != nil {
			h.injMu.Lock()
			if h.inputOwner == from {
				h.inputOrder.inCallback = true
				defer h.finishInputCallback(from)
			}
			h.injMu.Unlock()
		}
		h.cfg.OnInput(ev)
	}
	var traced *hostInput
	if h.itrace.on() {
		traced = h.traceInputStart(in, ev)
	}
	if h.inject == nil && traced != nil {
		h.traceInputEnd(traced, false, nil)
	}
	if h.inject != nil {
		injected, err := h.injectHeld(from, in.Seq, ev)
		if traced != nil {
			h.traceInputEnd(traced, injected, err)
		}
		if err != nil {
			h.inputErr.Add(1)
			return
		}
		if injected && ev.Type == input.TypeMouseMoveAbs {
			h.absTarget.Store(uint32(ev.MouseAbs.X)<<16 | uint32(ev.MouseAbs.Y))
			h.absMoves.Add(1)
		}
	}
}

// injectHeld injects ev from the session from, asking for Ctrl+Alt+Del
// when it is that, and notes what it holds down, unless Stop closed the
// injector, another session owns the input, from was retired, or the
// gamepad settings drop it. Checking and noting under injMu keeps a press,
// or a Ctrl+Alt+Del, from landing after its client's keys were let go of.
func (h *Host) injectHeld(from *transport.Session, seq uint32, ev input.Event) (bool, error) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if h.injClosed {
		return false, nil
	}
	if _, gone := h.retired[from]; gone || h.inputOwner != nil && h.inputOwner != from {
		return false, nil
	}
	h.inputOwner = from
	if from != nil && from.PeerFeatures()&wire.FeatureInputSync != 0 && !h.inputOrder.accept(seq, ev) {
		return false, nil
	}
	ok, err := h.injectLocked(ev)
	if ok && from != nil && ev.Type == input.TypeKey {
		if ev.Key.Pressed {
			h.watchKeysLocked(from)
		} else if !h.held.AnyKeyDown() {
			h.stopKeyWatchLocked()
		}
	}
	return ok, err
}

func (h *Host) injectLocked(ev input.Event) (bool, error) {
	h.secureAttention(ev)
	if ev.Type == input.TypeGamepad {
		if dropped, err := h.injectGamepad(ev); dropped || err != nil {
			return false, err
		}
	} else if err := h.inject.Inject(ev); err != nil {
		return false, err
	}
	h.held.Note(ev)
	if ev.Type == input.TypeMouseButton {
		bit := uint8(1) << ev.Button.Button
		if ev.Button.Pressed {
			h.inputOrder.down |= bit
		} else {
			h.inputOrder.down &^= bit
		}
	}
	return true, nil
}

// claimInput makes sess, just admitted, the session whose input is
// injected, letting go of what another session held.
func (h *Host) claimInput(sess *transport.Session) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if h.inputOwner != nil && h.inputOwner != sess {
		h.retireLocked(h.inputOwner)
	}
	delete(h.retired, sess)
	h.inputOwner = sess
}

// retireInput drops the rest of sess's input and lets go of what it held
// when it owns the input; a nil sess retires whichever session does. A
// session that ends after another took over leaves that one's keys down.
func (h *Host) retireInput(sess *transport.Session) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if sess == nil {
		sess = h.inputOwner
		if sess == nil {
			if h.inject != nil && !h.injClosed {
				h.releaseLocked()
			}
			return
		}
	}
	h.retireLocked(sess)
}

func (h *Host) retireLocked(sess *transport.Session) {
	if h.retired == nil {
		h.retired = make(map[*transport.Session]struct{})
	}
	h.retired[sess] = struct{}{}
	if h.inputOwner != sess {
		return
	}
	h.inputOwner = nil
	h.inputOrder = inputOrder{}
	if h.inject != nil && !h.injClosed {
		h.releaseLocked()
	}
}

// retireStream retires st's session unless st already ended, so a late
// stop cannot leave an ended session in retired for good.
func (h *Host) retireStream(st *stream) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if !st.inputDone {
		h.retireLocked(st.sess)
	}
}

// endInput lets go of what st's session held, when it owns the input,
// and drops it from retired once its session closed, when no callback of
// it can run any more.
func (h *Host) endInput(st *stream) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	st.inputDone = true
	h.retireLocked(st.sess)
	delete(h.retired, st.sess)
}

// closeInput lets go of what is held and closes an injector the host
// opened. A stream whose teardown outlives Stop then injects nothing.
func (h *Host) closeInput() {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if h.inject == nil || h.injClosed {
		return
	}
	h.releaseLocked()
	h.injClosed = true
	if h.cfg.Injector == nil {
		h.inject.Close()
	}
}

// InputSync clients refresh held keys every 150ms. Don't keep typing until
// the transport idle timeout if the client disappears without a release.
func (h *Host) watchKeysLocked(from *transport.Session) {
	const timeout = 500 * time.Millisecond
	h.stopKeyWatchLocked()
	legacy := from.PeerFeatures()&wire.FeatureInputSync == 0
	var received uint64
	if legacy {
		received = from.Stats().PacketsReceived
	}
	var timer *time.Timer
	timer = time.AfterFunc(timeout, func() {
		h.injMu.Lock()
		defer h.injMu.Unlock()
		if h.keyWatch != timer || h.inputOwner != from || h.injClosed {
			return
		}
		// Older clients have no snapshots; rely on authenticated packet activity.
		if legacy {
			if n := from.Stats().PacketsReceived; n != received {
				received = n
				timer.Reset(timeout)
				return
			}
		}
		h.keyWatch = nil
		h.releaseEventsLocked(h.held.ReleaseKeys())
	})
	h.keyWatch = timer
}

func (h *Host) stopKeyWatchLocked() {
	if h.keyWatch != nil {
		h.keyWatch.Stop()
		h.keyWatch = nil
	}
}

func (h *Host) releaseLocked() {
	h.stopKeyWatchLocked()
	h.inputOrder.down = 0
	h.releaseEventsLocked(h.held.Release())
}

func (h *Host) releaseEventsLocked(events []input.Event) {
	for _, ev := range events {
		if err := h.inject.Inject(ev); err != nil {
			h.logf("planck: let go of %+v: %v", ev, err)
		}
	}
}

// targetInput points the injector's absolute moves at the display a newly
// opened pipe captures: a virtual display, one that changed size or
// place, or the physical one.
func (h *Host) targetInput(info VideoInfo) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if t, ok := h.inject.(input.Targeter); ok && !h.injClosed {
		t.SetTarget(info.Display, info.Desktop)
		if info.Display.W > 0 {
			h.logf("planck: input on %+v of desktop %+v", info.Display, info.Desktop)
		}
	}
}

func (h *Host) traceInput(in wire.Input, recv int64) {
	h.mu.Lock()
	st := h.cur
	h.mu.Unlock()
	if st == nil {
		return
	}
	c := st.sess.Clock()
	h.inputTrace.add(inputTraceRow{Seq: in.Seq, Sent: c.ToLocal(in.Timestamp), Recv: recv, Injected: transport.Mono(), RTTNs: int64(c.RTT())})
}

func (h *Host) onControl(m wire.Message) {
	switch m := m.(type) {
	case *wire.PeerState:
		if clip := h.clip.Load(); clip != nil {
			clip.notify()
		}
	case *wire.RefInvalidate:
		h.mu.Lock()
		st := h.cur
		h.mu.Unlock()
		if st != nil {
			st.invalidateGap(m.FrameID, m.Last())
		}
	case *wire.StatsReport:
		h.mu.Lock()
		h.report = *m
		st := h.cur
		h.mu.Unlock()
		if st != nil && st.sess.PeerFeatures()&wire.FeatureHostStats != 0 {
			_ = st.sess.SendControl(st.hostStats())
		}
	case *wire.Resize:
		h.mu.Lock()
		st := h.cur
		h.mu.Unlock()
		if st != nil {
			st.requestResize(resizeReq{w: int(m.Width), h: int(m.Height), display: clientDisplayOf(m.Display)})
		}
	case *wire.SwitchDisplay:
		if st := h.current(); st != nil {
			st.requestDisplay(m.DisplayID)
		}
	case *wire.DisplayPhase:
		if st := h.current(); st != nil {
			st.phaseReport(m)
		}
	case *wire.InputTrace:
		h.askTrace(m.On)
	}
}

func (h *Host) current() *stream {
	h.mu.Lock()
	defer h.mu.Unlock()
	return h.cur
}

func (h *Host) onMic(hdr wire.AudioHeader, payload []byte) {
	if st := h.current(); st != nil && st.mic != nil {
		st.mic.push(hdr, payload)
	}
}

func (h *Host) liveSession() *transport.Session {
	if st := h.current(); st != nil {
		return st.sess
	}
	return nil
}

func (h *Host) peerReceivesClipboard() bool {
	st := h.current()
	return st != nil && st.sess.PeerState().ClipboardRecv
}

// micStatus is the virtual input device the client's microphone would
// play into, or why there is none.
func (h *Host) micStatus() (audio.VirtualMic, string) {
	if h.cfg.NoMic {
		return audio.VirtualMic{}, "The host turned the microphone off"
	}
	find := h.cfg.FindVirtualMic
	if find == nil {
		find = audio.FindVirtualMic
	}
	dev, err := find(h.cfg.MicDevice)
	switch {
	case err == nil:
		return dev, ""
	case errors.Is(err, audio.ErrNoVirtualMic):
		return audio.VirtualMic{}, audio.VirtualMicHint
	case errors.Is(err, audio.ErrVirtualMicSetup):
		return audio.VirtualMic{}, strings.TrimPrefix(err.Error(), "audio: ")
	}
	return audio.VirtualMic{}, "Virtual mic unavailable: " + err.Error()
}

// SetClipboard changes what the host shares, at once.
func (h *Host) SetClipboard(c ClipboardConfig) {
	h.mu.Lock()
	if h.stopping {
		h.mu.Unlock()
		return
	}
	if sync := h.clip.Load(); sync != nil {
		sync.setConfig(c)
	} else if c.any() {
		clip := openClipSync(h.cfg.OpenClipboard, c, h.liveSession, h.peerReceivesClipboard, h.logf)
		h.clip.Store(clip)
		if clip != nil && h.cur != nil {
			clip.connected(h.cur.sess)
		}
	}
	h.mu.Unlock()
	if st := h.current(); st != nil {
		st.sendPeerState()
	}
}

// Stats is a snapshot for a UI or a log line.
func (h *Host) Stats() HostStats {
	h.mu.Lock()
	st, report, lastErr := h.cur, h.report, h.lastErr
	h.mu.Unlock()
	out := HostStats{Report: report, Sessions: h.sessions.Load(), InputEvents: h.inputs.Load(),
		InputErrors: h.inputErr.Load(), LastError: lastErr}
	if st != nil {
		st.fill(&out)
	}
	if sync := h.clip.Load(); sync != nil {
		out.Clipboard = sync.stats()
	}
	return out
}

func (h *Host) closeClipboard() {
	if sync := h.clip.Swap(nil); sync != nil {
		sync.close()
	}
}

func (h *Host) closeDisplays() {
	if err := h.closeVDD(); err != nil {
		h.logf("planck: virtual display driver: %v", err)
	}
}

// Stop disconnects the client and closes the listeners.
func (h *Host) Stop() {
	h.stopOnce.Do(func() {
		if h.cancel != nil {
			h.cancel()
		}
		h.mu.Lock()
		h.stopping = true
		srv, st := h.srv.Load(), h.cur
		h.mu.Unlock()
		if srv != nil {
			srv.Close()
		}
		if h.disc != nil {
			h.disc.Close()
		}
		if !h.within(func() {
			if st != nil {
				h.stopStream(st)
			}
			h.wg.Wait()
		}) {
			h.fail("the host's streams took over %v to stop; stopping without them", h.stopWait)
		}
		if !h.within(h.closeInput, h.closeClipboard, h.closeDisplays) {
			h.fail("the host's input, clipboard, or virtual displays took over %v to close; stopping without them", h.stopWait)
		}
		h.stopTrace()
		h.setStarted(false)
		close(h.done)
	})
}

// Control and datagram streams race. A newer edge wins only for its own
// control: mouse motion cannot invalidate a keyboard release snapshot.
type inputStamp struct {
	seq uint32
	set bool
}

func (s *inputStamp) advance(seq uint32) bool {
	if s.set && int32(seq-s.seq) <= 0 {
		return false
	}
	s.seq, s.set = seq, true
	return true
}

type inputOrder struct {
	// Each session has a single media receive goroutine. Retiring it
	// clears both fields along with its sequence numbers.
	inCallback bool
	pending    *wire.InputState
	barrier    inputStamp
	keys       [256]inputStamp
	buttons    [input.ButtonX2 + 1]inputStamp
	pads       [input.MaxGamepads]inputStamp
	down       uint8
}

func (o *inputOrder) accept(seq uint32, ev input.Event) bool {
	switch ev.Type {
	case input.TypeKey:
		return ev.Key.Usage < 256 && o.keys[ev.Key.Usage].advance(seq)
	case input.TypeMouseButton:
		return o.buttons[ev.Button.Button].advance(seq)
	case input.TypeGamepad:
		return o.pads[ev.Gamepad.Index].advance(seq)
	}
	return !o.barrier.set || int32(seq-o.barrier.seq) > 0
}

func (h *Host) finishInputCallback(from *transport.Session) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if from != h.inputOwner {
		return
	}
	h.inputOrder.inCallback = false
	if pending := h.inputOrder.pending; pending != nil {
		h.inputOrder.pending = nil
		if !h.injClosed {
			h.reconcileKeysLocked(pending)
		}
	}
}

func (h *Host) reconcileInput(from *transport.Session, m *wire.InputState) {
	h.injMu.Lock()
	defer h.injMu.Unlock()
	if h.injClosed || h.inject == nil || from != h.inputOwner || !h.inputOrder.barrier.advance(m.Seq) {
		return
	}
	if from != nil && len(m.Keys) != 0 {
		h.watchKeysLocked(from)
	}
	apply := func(ev input.Event) {
		if _, err := h.injectLocked(ev); err != nil {
			h.inputErr.Add(1)
		}
	}
	for b := input.ButtonLeft; b <= input.ButtonX2; b++ {
		bit := uint8(1) << b
		if h.inputOrder.buttons[b].advance(m.Seq) && (h.inputOrder.down^m.Buttons)&bit != 0 {
			apply(input.Event{Type: input.TypeMouseButton, Button: input.MouseButton{Button: b, Pressed: m.Buttons&bit != 0}})
		}
	}
	for i := range input.MaxGamepads {
		if m.Detached&(1<<i) != 0 && h.inputOrder.pads[i].advance(m.Seq) {
			apply(input.Event{Type: input.TypeGamepad, Gamepad: input.GamepadState{Index: uint8(i)}})
		}
	}
	if h.inputOrder.inCallback {
		pending := *m
		pending.Keys = slices.Clone(m.Keys)
		h.inputOrder.pending = &pending
		return
	}
	h.reconcileKeysLocked(m)
}

func (h *Host) reconcileKeysLocked(m *wire.InputState) {
	var keys [256]bool
	for _, u := range m.Keys {
		keys[u] = true
	}
	// Release normal keys before modifiers and press modifiers before keys.
	for pass := 0; pass < 2; pass++ {
		for u := uint16(1); u < 256; u++ {
			mod := u >= input.KeyLeftControl && u <= input.KeyRightGUI
			if (mod == keys[u]) != (pass == 0) || !h.inputOrder.keys[u].advance(m.Seq) || h.held.KeyDown(u) == keys[u] {
				continue
			}
			mods := h.held.Modifiers()
			if mod {
				bit := uint8(1) << (u - input.KeyLeftControl)
				if keys[u] {
					mods |= bit
				} else {
					mods &^= bit
				}
			}
			if _, err := h.injectLocked(input.Event{Type: input.TypeKey, Key: input.KeyEvent{Usage: u, Pressed: keys[u], Modifiers: mods}}); err != nil {
				h.inputErr.Add(1)
			}
		}
	}
}
