package transport

import (
	"context"
	"crypto/sha256"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"net"
	"time"

	"github.com/planckdotgg/planck/pkg/fec"
	"github.com/planckdotgg/planck/pkg/ratectl"
	"github.com/planckdotgg/planck/pkg/wire"
	"github.com/quic-go/quic-go"
)

// SendAudio sends one Opus packet (host only).
func (s *Session) SendAudio(seq uint32, ts int64, opus []byte) error {
	if !s.isHost {
		return ErrWrongRole
	}
	if AEADOverhead+wire.AudioHeaderLen+len(opus) > s.maxDgram {
		return ErrTooBig
	}
	s.sealMu.Lock()
	defer s.sealMu.Unlock()
	b := s.txBuf[:AEADHeaderLen+wire.AudioHeaderLen+len(opus)]
	h := wire.AudioHeader{Seq: seq, Timestamp: ts}
	h.Put(b[AEADHeaderLen:])
	copy(b[AEADHeaderLen+wire.AudioHeaderLen:], opus)
	return s.sealAndWriteLocked(b)
}

// SendMic sends one packet of the client's microphone (client only, to a
// host with wire.FeatureMic). h.Flow is set to wire.FlowMic.
func (s *Session) SendMic(h wire.AudioHeader, payload []byte) error {
	if s.isHost {
		return ErrWrongRole
	}
	if s.peerFeatures&wire.FeatureMic == 0 {
		return ErrPeerUnsupported
	}
	if AEADOverhead+wire.AudioHeaderLen+len(payload) > s.maxDgram {
		return ErrTooBig
	}
	h.Flow = wire.FlowMic
	s.sealMu.Lock()
	defer s.sealMu.Unlock()
	b := s.txBuf[:AEADHeaderLen+wire.AudioHeaderLen+len(payload)]
	h.Put(b[AEADHeaderLen:])
	copy(b[AEADHeaderLen+wire.AudioHeaderLen:], payload)
	return s.sealAndWriteLocked(b)
}

// SendClipboard writes one clipboard item on this side's clipboard stream,
// opening it on first use, to a peer with wire.FeatureClipboard. It blocks
// until the item is handed to QUIC; video and input do not wait on it.
func (s *Session) SendClipboard(ctx context.Context, c *wire.Clip) error {
	if s.peerFeatures&wire.FeatureClipboard == 0 {
		return ErrPeerUnsupported
	}
	if len(c.Data) > wire.MaxClip {
		return wire.ErrClipTooLarge
	}
	s.clipMu.Lock()
	defer s.clipMu.Unlock()
	if s.clipOut == nil {
		str, err := s.conn.OpenUniStreamSync(ctx)
		if err != nil {
			return err
		}
		if _, err := str.Write([]byte{wire.StreamClipboard}); err != nil {
			str.CancelWrite(0)
			return err
		}
		s.clipOut = str
	}
	stop := context.AfterFunc(ctx, func() { s.clipOut.SetWriteDeadline(time.Now()) })
	err := wire.WriteClip(s.clipOut, c)
	stop()
	if err != nil {
		if !errors.Is(err, wire.ErrClipTooLarge) && !errors.Is(err, wire.ErrClipFormat) {
			// A part-written frame cannot be resumed; the next item opens
			// a new stream.
			s.clipOut.CancelWrite(0)
			s.clipOut = nil
		}
		return err
	}
	s.stats.clipSent.Add(1)
	return nil
}

func (s *Session) uniAcceptLoop() {
	ctx := s.conn.Context()
	for {
		str, err := s.conn.AcceptUniStream(ctx)
		if err != nil {
			return
		}
		s.wg.Go(func() { s.readUni(str) })
	}
}

func (s *Session) filesEnabled() bool {
	return !s.h.FilesDisabled && s.h.FileControl != nil && s.peerFeatures&wire.FeatureFileTransfer != 0
}

func (s *Session) readUni(str *quic.ReceiveStream) {
	defer str.CancelRead(0)
	_ = str.SetReadDeadline(time.Now().Add(10 * time.Second))
	var kind [1]byte
	if _, err := io.ReadFull(str, kind[:]); err != nil {
		return
	}
	switch kind[0] {
	case wire.StreamClipboard:
		if s.h.Clipboard != nil {
			_ = str.SetReadDeadline(time.Time{})
			s.readClips(str)
		}
	case wire.StreamFileTransfer:
		if !s.filesEnabled() || s.h.FileStream == nil {
			return
		}
		select {
		case s.fileSlots <- struct{}{}:
			defer func() { <-s.fileSlots }()
		default:
			return
		}
		var hdr wire.FileHeader
		if binary.Read(str, binary.BigEndian, &hdr) == nil {
			s.h.FileStream(s, hdr, str)
		}
	}
}

// SendFileStream writes one file and its digest. The receiver confirms publication separately.
func (s *Session) SendFileStream(ctx context.Context, h wire.FileHeader, r io.Reader) error {
	if !s.filesEnabled() || s.isHost {
		return ErrWrongRole
	}
	if h.DeclaredSize > wire.MaxFileBytes || h.FileIndex >= wire.MaxFiles {
		return wire.ErrTooLarge
	}
	select {
	case s.fileSlots <- struct{}{}:
		defer func() { <-s.fileSlots }()
	case <-ctx.Done():
		return ctx.Err()
	case <-s.done:
		return ErrClosed
	}
	str, err := s.conn.OpenUniStreamSync(ctx)
	if err != nil {
		return err
	}
	stop := context.AfterFunc(ctx, func() { str.CancelWrite(1) })
	defer stop()
	complete := false
	defer func() {
		if !complete {
			str.CancelWrite(1)
		}
	}()
	_ = str.SetWriteDeadline(time.Now().Add(30 * time.Second))
	if _, err = str.Write([]byte{wire.StreamFileTransfer}); err != nil {
		return err
	}
	if err = binary.Write(str, binary.BigEndian, h); err != nil {
		return err
	}
	hash := sha256.New()
	buf := make([]byte, 64<<10)
	for left := h.DeclaredSize; left > 0; {
		part := buf[:min(left, uint64(len(buf)))]
		if _, err = io.ReadFull(r, part); err != nil {
			return err
		}
		_ = str.SetWriteDeadline(time.Now().Add(30 * time.Second))
		if _, err = str.Write(part); err != nil {
			return err
		}
		hash.Write(part)
		left -= uint64(len(part))
		if left > 0 {
			time.Sleep(time.Millisecond)
		}
	}
	if n, e := r.Read(buf[:1]); n != 0 || e != io.EOF {
		return errors.New("transfer source changed")
	}
	if _, err = str.Write(hash.Sum(nil)); err != nil {
		return err
	}
	complete = true
	return str.Close()
}

func (s *Session) readClips(str *quic.ReceiveStream) {
	for {
		c, err := wire.ReadClip(str, wire.MaxClip)
		switch {
		case err == nil:
			s.stats.clipRecv.Add(1)
			s.h.Clipboard(c)
		case errors.Is(err, wire.ErrClipTooLarge), errors.Is(err, wire.ErrClipHash), errors.Is(err, wire.ErrClipFormat):
			s.stats.clipRefused.Add(1)
		default:
			str.CancelRead(0)
			return
		}
	}
}

// SendRumble sends a gamepad rumble command (host only).
func (s *Session) SendRumble(r wire.Rumble) error {
	if !s.isHost {
		return ErrWrongRole
	}
	s.sealMu.Lock()
	defer s.sealMu.Unlock()
	pl := r.Put(s.txBuf[AEADHeaderLen:])
	return s.sealAndWriteLocked(s.txBuf[:AEADHeaderLen+len(pl)])
}

// SendInput sends one input event (client only). For two seconds after a
// frame missed a datagram, and when the host drops duplicate Seqs, the
// previous event goes out again just ahead of it, so one lost datagram
// does not lose an event.
func (s *Session) SendInput(in wire.Input) error {
	if s.isHost {
		return ErrWrongRole
	}
	s.sealMu.Lock()
	defer s.sealMu.Unlock()
	now := Mono()
	if loss := s.lossAt.Load(); loss != 0 && now-loss < int64(redundantInputFor) &&
		s.peerFeatures&wire.FeatureInputDedup != 0 && s.lastInputAt != 0 && now-s.lastInputAt < int64(redundantInputAge) {
		pl := s.lastInput.Put(s.txBuf[AEADHeaderLen:])
		if s.sealAndWriteLocked(s.txBuf[:AEADHeaderLen+len(pl)]) == nil {
			s.stats.inputResent.Add(1)
		}
	}
	s.lastInput, s.lastInputAt = in, now
	pl := in.Put(s.txBuf[AEADHeaderLen:])
	return s.sealAndWriteLocked(s.txBuf[:AEADHeaderLen+len(pl)])
}

func (s *Session) sealAndWriteLocked(pkt []byte) error {
	if !s.havePeer {
		return ErrNoPeer
	}
	sealed := s.sealer.Seal(pkt, pkt[AEADHeaderLen:])
	if s.impair != nil {
		return s.impairLocked(sealed)
	}
	return s.writeLocked(sealed)
}

func (s *Session) impairLocked(sealed []byte) error {
	before := s.impair.Dropped
	err := s.impair.Send(sealed)
	if s.impair.Dropped != before {
		s.stats.simDrop.Add(1)
	}
	return err
}

func (s *Session) writeLocked(sealed []byte) error {
	n, err := s.train.flush(s.peer)
	s.stats.sent.Add(uint64(n))
	if err != nil {
		return err
	}
	if _, err := s.udp.WriteToUDPAddrPort(sealed, s.peer); err != nil {
		return err
	}
	s.stats.sent.Add(1)
	return nil
}

// SendControl queues a control message. It does not block.
func (s *Session) SendControl(m wire.Message) error {
	if m.Type() >= wire.MsgFileOffer && m.Type() <= wire.MsgFileCancel && !s.filesEnabled() {
		return ErrWrongRole
	}
	select {
	case <-s.done:
		return ErrClosed
	default:
	}
	select {
	case s.ctrlOut <- m:
		return nil
	default:
		return ErrControlBacklog
	}
}

// recvLoop reads, opens and handles every media datagram on one goroutine
// (on macOS and Windows its own thread at a raised class; see rawReader):
// input reaches its handler, and a video shard the FEC decoder, with no
// hand-off to another goroutine.
func (s *Session) recvLoop() {
	defer s.wg.Done()
	read := newMediaReader(s.udp)
	for {
		n, from, err := read(s.rxBuf)
		if err != nil {
			select {
			case <-s.done:
				return
			default:
			}
			if errors.Is(err, net.ErrClosed) {
				return
			}
			continue
		}
		plain, err := s.opener.Open(s.rxBuf[:n])
		if err != nil || len(plain) == 0 {
			s.stats.authFail.Add(1)
			continue
		}
		s.stats.recv.Add(1)
		if s.isHost && from != s.lastFrom {
			s.lastFrom = from
			s.sealMu.Lock()
			s.peer, s.havePeer = from, true
			s.sealMu.Unlock()
		}
		if s.isHost {
			s.markMediaUp()
		}
		s.handleMedia(plain, Mono())
	}
}

func (s *Session) markMediaUp() {
	s.mediaUpOnce.Do(func() { close(s.mediaUp) })
}

func (s *Session) handleMedia(plain []byte, now int64) {
	switch plain[0] {
	case wire.KindPing:
		var p wire.Ping
		if p.Parse(plain) == nil {
			s.sealMu.Lock()
			pong := wire.Pong{Seq: p.Seq, T0: p.T0, T1: now, T2: Mono()}
			pl := pong.Put(s.txBuf[AEADHeaderLen:])
			_ = s.sealAndWriteLocked(s.txBuf[:AEADHeaderLen+len(pl)])
			s.sealMu.Unlock()
		}
	case wire.KindPong:
		var p wire.Pong
		if p.Parse(plain) == nil {
			s.clock.Add(p, now)
			s.markMediaUp()
			if tap := s.pongTap.Load(); tap != nil {
				select {
				case *tap <- time.Duration((now - p.T0) - (p.T2 - p.T1)):
				default:
				}
			}
		}
	case wire.KindProbe:
		var h wire.ProbeHeader
		if c := s.probe.Load(); c != nil && !s.isHost && h.Parse(plain) == nil {
			c.record(h, now)
		}
	case wire.KindVideo:
		if !s.isHost {
			s.handleVideo(plain, now)
		}
	case wire.KindFeedback:
		var fb wire.Feedback
		if s.isHost && fb.Parse(plain) == nil {
			s.handleFeedback(fb, now)
		}
	case wire.KindAudio:
		h, payload, err := wire.ParseAudio(plain)
		switch {
		case err != nil:
		case !s.isHost && h.Flow == wire.FlowDesktop && s.h.Audio != nil:
			s.h.Audio(h, payload)
		case s.isHost && h.Flow == wire.FlowMic && s.h.Mic != nil:
			s.h.Mic(h, payload)
		}
	case wire.KindInput:
		var in wire.Input
		if !s.isHost || s.h.Input == nil || in.Parse(plain) != nil {
			return
		}
		if s.inputs.seen(in.Seq) {
			s.stats.inputDup.Add(1)
			return
		}
		s.h.Input(s, in)
	case wire.KindRumble:
		var r wire.Rumble
		if !s.isHost && s.h.Rumble != nil && r.Parse(plain) == nil {
			s.h.Rumble(r)
		}
	}
}

func (s *Session) handleVideo(plain []byte, now int64) {
	res, err := s.dec.Push(plain)
	if err != nil {
		return
	}
	if fs := &s.firstSeen[res.Info.FrameID%sentRingSize]; fs.id != res.Info.FrameID || fs.at == 0 {
		fs.id, fs.at = res.Info.FrameID, now
	}
	if s.intra.Load() {
		if s.hasPending && newerID(res.Info.FrameID, s.pendingInfo.FrameID) {
			s.deliverPartial(s.pendingInfo)
		}
		if !s.hasPending || newerID(res.Info.FrameID, s.pendingInfo.FrameID) {
			s.pendingInfo, s.hasPending = res.Info, true
		}
	}
	if res.SliceReady && s.h.VideoSlice != nil {
		s.h.VideoSlice(VideoSlice{
			Info:      res.Info,
			Index:     res.SliceIndex,
			Data:      s.dec.Slice(res.Info.FrameID, res.SliceIndex),
			Recovered: res.Recovered,
		})
	}
	if !res.FrameComplete {
		if s.pendingFB {
			s.sendFeedback(wire.Feedback{FrameID: s.finID})
		}
		return
	}
	s.stats.complete.Add(1)
	late := false
	if s.intra.Load() {
		late = s.delivered && !newerID(res.Info.FrameID, s.lastDelivered)
		if !late {
			s.lastDelivered, s.delivered = res.Info.FrameID, true
		}
	}
	if s.h.VideoFrame != nil && !late {
		var ok bool
		s.frameBuf, ok = s.dec.AppendFrame(s.frameBuf[:0], res.Info.FrameID)
		if ok {
			s.h.VideoFrame(res.Info, s.frameBuf)
		}
	}
	s.sendFeedback(wire.Feedback{FrameID: res.Info.FrameID, ArrivalTS: now, Bytes: uint32(res.FrameBytes)})
}

// onFrameFinal runs inside Decoder.Push when a frame leaves the window. Its
// shard counts accumulate until the next feedback; a lost frame also sends
// a rate-limited PLI and forces feedback out on the next video packet, so
// the host hears about loss even when no frame completes.
func (s *Session) onFrameFinal(st fec.FrameStats) {
	s.finRecv += st.RecvShards
	s.finSent += st.SentShards
	s.finID = st.FrameID
	s.hasFin = true
	s.stats.recovered.Add(uint64(st.SlicesRecovered))
	s.shards.add(uint64(st.SentShards), uint64(min(st.RecvShards, st.SentShards)))
	if st.RecvShards < st.SentShards {
		s.lossAt.Store(Mono())
	}
	if st.Complete {
		return
	}
	s.finLost = true
	s.pendingFB = true
	s.stats.lost.Add(1)
	if s.intra.Load() || s.refInv {
		// An intra frame loses nothing past itself; with reference
		// invalidation the application asks for the frame itself.
		return
	}
	now := Mono()
	gap := max(int64(minPLIInterval), 2*int64(s.clock.RTT()))
	if !s.sentPLI || now-s.lastPLI >= gap {
		if s.SendControl(&wire.PLI{}) == nil {
			s.sentPLI = true
			s.lastPLI = now
			s.stats.pliSent.Add(1)
		}
	}
}

func (s *Session) sendFeedback(fb wire.Feedback) {
	if s.hasFin {
		fb.HasFinal = true
		fb.FinalOK = !s.finLost
		fb.FinalFrameID = s.finID
		fb.FinalRecv = uint16(min(s.finRecv, 0xffff))
		fb.FinalSent = uint16(min(s.finSent, 0xffff))
		s.finRecv, s.finSent, s.finLost, s.hasFin = 0, 0, false, false
	}
	s.pendingFB = false
	s.sealMu.Lock()
	pl := fb.Put(s.txBuf[AEADHeaderLen:])
	_ = s.sealAndWriteLocked(s.txBuf[:AEADHeaderLen+len(pl)])
	s.sealMu.Unlock()
}

func (s *Session) handleFeedback(fb wire.Feedback, now int64) {
	s.stats.feedback.Add(1)
	a := ratectl.Ack{Now: now, RTT: s.clock.RTT(), Loss: -1, Bytes: int(fb.Bytes)}
	if fb.ArrivalTS != 0 {
		if sent, ok := s.lookupSent(fb.FrameID); ok {
			a.SendTS, a.ArrivalTS = sent.at, fb.ArrivalTS
		}
	}
	if fb.HasFinal && fb.FinalSent > 0 {
		s.policy.Observe(int(fb.FinalRecv), int(fb.FinalSent))
		a.Loss = 1 - float64(min(fb.FinalRecv, fb.FinalSent))/float64(fb.FinalSent)
		a.FrameLost = !fb.FinalOK
	}
	s.rcMu.Lock()
	d := s.rc.Update(a)
	s.rcMu.Unlock()
	s.target.Store(int64(d.TargetKbps))
	if d.RequestKeyframe && !s.refInv {
		s.keyframe.Store(true)
	}
}

func (s *Session) pingLoop() {
	defer s.wg.Done()
	t := time.NewTicker(probeInterval)
	defer t.Stop()
	fast := true
	for {
		select {
		case <-s.done:
			return
		case <-t.C:
		}
		if fast {
			select {
			case <-s.mediaUp:
				fast = false
				t.Reset(s.pingInterval)
			default:
			}
		}
		s.sealMu.Lock()
		if s.havePeer {
			s.pingSeq++
			p := wire.Ping{Seq: s.pingSeq, T0: Mono()}
			pl := p.Put(s.txBuf[AEADHeaderLen:])
			_ = s.sealAndWriteLocked(s.txBuf[:AEADHeaderLen+len(pl)])
		}
		s.sealMu.Unlock()
	}
}

func (s *Session) ctrlReadLoop() {
	defer s.wg.Done()
	for {
		m, err := wire.ReadMessage(s.ctrl)
		if err != nil {
			s.shutdown(fmt.Errorf("transport: control stream: %w", err))
			return
		}
		switch m := m.(type) {
		case *wire.FileOffer, *wire.FileDecision, *wire.FileProgress, *wire.FileCancel:
			if s.filesEnabled() {
				s.h.FileControl(s, m)
			}
			continue
		case *wire.InputState:
			if s.isHost && s.peerFeatures&wire.FeatureInputSync != 0 && s.h.InputState != nil {
				s.h.InputState(s, m)
			}
			continue
		case *wire.PLI:
			s.stats.pliRecv.Add(1)
			if s.isHost {
				s.keyframe.Store(true)
			}
		case *wire.PeerState:
			s.peerState.Store(m)
		case *wire.ProbeRequest:
			if s.isHost && s.serveProbes {
				s.serveProbe(m)
			}
			continue
		case *wire.ProbeDone:
			if !s.isHost {
				s.onProbeDone(m)
			}
			continue
		case *wire.Goodbye:
			if s.h.Control != nil {
				s.h.Control(m)
			}
			s.shutdown(fmt.Errorf("transport: peer said goodbye (%d): %s", m.Reason, m.Message))
			return
		}
		if s.h.Control != nil {
			s.h.Control(m)
		}
	}
}

func (s *Session) ctrlWriteLoop() {
	defer s.wg.Done()
	for {
		select {
		case <-s.done:
			return
		case m := <-s.ctrlOut:
			if err := wire.WriteMessage(s.ctrl, m); err != nil {
				s.shutdown(fmt.Errorf("transport: control write: %w", err))
				return
			}
			if bye, ok := m.(*wire.Goodbye); ok {
				// QUIC close can discard queued stream bytes. Give a reasoned
				// goodbye time to reach the peer and trigger its own close.
				if bye.Message != "" {
					select {
					case <-s.done:
						return
					case <-time.After(250 * time.Millisecond):
					}
				}
				s.shutdown(ErrClosed)
				return
			}
		}
	}
}

func (s *Session) shutdown(err error) {
	s.closeOnce.Do(func() {
		s.errMu.Lock()
		s.err = err
		s.errMu.Unlock()
		close(s.done)
		_ = s.conn.CloseWithError(0, "")
		_ = s.udp.Close()
	})
}

// ClosedByPeer reports whether err, a session's Err, is the peer closing
// the session on purpose. A goodbye can be lost with the close that
// follows it, which still tells an orderly end from a lost connection.
func ClosedByPeer(err error) bool {
	var ae *quic.ApplicationError
	return errors.As(err, &ae) && ae.Remote && ae.ErrorCode == 0
}

// Err is why the session ended, or nil while it runs.
func (s *Session) Err() error {
	s.errMu.Lock()
	defer s.errMu.Unlock()
	return s.err
}

// Close says goodbye to the peer, tears the session down and waits for its
// goroutines.
func (s *Session) Close() error {
	if s.SendControl(&wire.Goodbye{Reason: wire.GoodbyeNormal}) == nil {
		select {
		case <-s.done:
		case <-time.After(time.Second):
		}
	}
	s.shutdown(ErrClosed)
	s.wg.Wait()
	return nil
}
