package main

import (
	"bufio"
	"bytes"
	"cmp"
	"context"
	"errors"
	"fmt"
	"io"
	"math"
	"net"
	"net/textproto"
	"net/url"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

// This is all of HTTP/1.1 (RFC 9112) that the reporter needs: one request and its answer over each connection. Go's own
// net/http would make the program almost twice as large, and the panel has to hold it for four systems (cmd/pack).

const longestHead = 16 << 10 // all lines in front of a body. The panel sends about 100 bytes

// Two sizes of a body that is not announced as a number of bytes.
const (
	inChunks    = -1
	untilClosed = -2
)

var (
	errAddress = errors.New("the panel address in config.json is not valid")
	errTooLong = errors.New("the answer of the panel is too long")
	errDamaged = errors.New("not HTTP/1.1") // a person reads "cannot reach the panel", see inWords
)

// exchange sends a message, or only a question if there is none, and reads an answer of up to most bytes. It goes straight
// to the panel. A proxy could not reach it, and following a redirect would hand the device key to another host. As soon as
// the head of the answer has arrived, there is a status, also when the rest is damaged, too long or never comes.
func exchange(ctx context.Context, address string, message []byte, most int64, headers ...string) (status int, answer []byte, err error) {
	u, err := url.Parse(address)
	if err != nil {
		return 0, nil, errAddress
	}
	if u.Scheme != "http" || u.Host == "" {
		return 0, nil, errDamaged
	}
	method := "GET"
	if message != nil {
		method = "POST"
		headers = append(headers, "Content-Length: "+strconv.Itoa(len(message)))
	}
	var request bytes.Buffer
	for _, line := range append([]string{method + " " + u.RequestURI() + " HTTP/1.1", "Host: " + u.Host, "Connection: close"}, headers...) {
		// The address and the key come from a file that people edit. They must not add lines of their own.
		if strings.ContainsFunc(line, func(r rune) bool { return r < ' ' && r != '\t' || r == 0x7f }) {
			return 0, nil, errDamaged
		}
		request.WriteString(strings.TrimRight(line, " \t") + "\r\n") // the panel would take a space for a part of the key
	}
	request.WriteString("\r\n")
	request.Write(message)

	// IPv4 only: a Mac would otherwise wait seconds for an IPv6 address the panel does not have.
	conn, err := (&net.Dialer{Timeout: sendTimeout}).DialContext(ctx, "tcp4", net.JoinHostPort(u.Hostname(), cmp.Or(u.Port(), "80")))
	if err != nil {
		return 0, nil, cmp.Or(ctx.Err(), err)
	}
	defer conn.Close()
	defer context.AfterFunc(ctx, func() { conn.Close() })()
	// The panel answers a message that is too long for it without reading it. When the sending fails, so does the reading.
	go conn.Write(request.Bytes())
	from := &steady{Conn: conn}
	if status, answer, err = newIncoming(from).answer(most); err != nil {
		err = cmp.Or(ctx.Err(), from.err, err) // half a line looks damaged, but the reason is that nothing more came
	}
	return status, answer, err
}

// fetch gets a list or a program of up to most bytes from the panel. That needs no key. A program can take longer than 5
// seconds, so they count from one piece to the next. Nothing is written before everything has arrived.
func fetch(ctx context.Context, address string, to io.Writer, most int64) error {
	status, answer, err := exchange(ctx, address, nil, most)
	switch {
	case status != 0 && status != 200:
		return unexpected(status)
	case err != nil:
		return inWords(err)
	}
	_, err = to.Write(answer)
	return err
}

// receive takes messages in the panel's place, each over a connection of its own, until the listener is closed. It knows only
// the three addresses that reporters use.
func receive(listener net.Listener, take func(path, key string, message []byte) (status int, answer []byte)) {
	for {
		conn, err := listener.Accept()
		if errors.Is(err, net.ErrClosed) {
			return
		}
		if err != nil { // the computer has too many files open, for example
			time.Sleep(time.Second)
			continue
		}
		go func() {
			defer conn.Close()
			in := newIncoming(&steady{Conn: conn})
			parts, headers, size, err := in.head(requestLine)
			if err != nil {
				return
			}
			if message, err := in.body(size, 4096); err == nil {
				key, _ := strings.CutPrefix(headers.Get("Authorization"), "Bearer ")
				status, answer := take(parts[1], key, message)
				head := fmt.Sprintf("HTTP/1.1 %d \r\n", status)
				if status != 204 {
					head += fmt.Sprintf("Content-Length: %d\r\n", len(answer))
				}
				conn.Write(append([]byte(head+"\r\n"), answer...))
			}
		}()
	}
}

// steady gives up when nothing arrives for 5 seconds. It keeps the error, because textproto drops some and reads on.
type steady struct {
	net.Conn
	err error
}

func (s *steady) Read(b []byte) (n int, err error) {
	if s.err == nil {
		s.SetReadDeadline(time.Now().Add(sendTimeout))
		n, s.err = s.Conn.Read(b)
	}
	return n, s.err
}

// incoming is a request or an answer that is arriving.
type incoming struct {
	*textproto.Reader
	limited *io.LimitedReader // what it reads from. Endless lines would otherwise fill the memory
}

func newIncoming(from io.Reader) incoming {
	limited := &io.LimitedReader{R: from, N: longestHead}
	return incoming{textproto.NewReader(bufio.NewReader(limited)), limited}
}

var (
	requestLine = regexp.MustCompile(`^POST (/api/v1/(?:proof|usage|computer)) HTTP/1\.\d\r?\n$`)
	statusLine  = regexp.MustCompile(`^HTTP/1\.\d +([1-9]\d\d)( .*)?\r?\n$`)
	chunkLine   = regexp.MustCompile(`^([0-9A-Fa-f]+)[ \t]*(;[^\r]*)?\r\n$`)
	emptyLine   = regexp.MustCompile(`^\r\n$`)
)

// line reads a line, which has to look like this, and returns its parts.
func (in incoming) line(like *regexp.Regexp) (parts []string, err error) {
	line, err := in.R.ReadSlice('\n') // at most 4096 bytes
	if err != nil {
		return nil, err
	}
	if parts = like.FindStringSubmatch(string(line)); parts == nil {
		return nil, errDamaged
	}
	return parts, nil
}

func (in incoming) answer(most int64) (status int, body []byte, err error) {
	var size int64
	for status < 200 { // 1xx only says that the answer will come
		var parts []string
		if parts, _, size, err = in.head(statusLine); err != nil {
			return 0, nil, err
		}
		status, _ = strconv.Atoi(parts[1])
	}
	if status == 204 || status == 304 { // no body, whatever the headers say
		return status, nil, nil
	}
	body, err = in.body(size, most)
	return status, body, err
}

// head reads everything in front of a body: the first line, of which it returns the parts, and the headers, which say how
// long the body is (RFC 9112, 6.3).
func (in incoming) head(first *regexp.Regexp) (parts []string, headers textproto.MIMEHeader, size int64, err error) {
	if parts, err = in.line(first); err != nil {
		return nil, nil, 0, err
	}
	if headers, err = in.ReadMIMEHeader(); err != nil {
		return nil, nil, 0, err
	}
	size = untilClosed
	if lengths := headers["Content-Length"]; lengths != nil {
		n, err := strconv.ParseUint(strings.Join(slices.Compact(lengths), ", "), 10, 63) // two different lengths are none
		if err != nil {
			return nil, nil, 0, err
		}
		size = int64(n)
	}
	if coding := headers["Transfer-Encoding"]; coding != nil { // counts more than a length
		if len(coding) > 1 || !strings.EqualFold(coding[0], "chunked") {
			return nil, nil, 0, errDamaged
		}
		size = inChunks
	}
	return parts, headers, size, nil
}

func (in incoming) body(size, most int64) ([]byte, error) {
	in.limited.N = math.MaxInt64 // from here on, most is the limit
	if size == untilClosed {
		body, err := io.ReadAll(io.LimitReader(in.R, most))
		if _, end := in.R.ReadByte(); end != io.EOF { // only the end may follow
			err = cmp.Or(end, errTooLong)
		}
		return body, err
	}
	var body bytes.Buffer
	add := func(size int64) error {
		if size > most-int64(body.Len()) {
			return errTooLong
		}
		_, err := io.CopyN(&body, in.R, size)
		return err
	}
	if size != inChunks {
		err := add(size)
		return body.Bytes(), err
	}
	for {
		parts, err := in.line(chunkLine)
		if err != nil {
			return nil, err
		}
		n, err := strconv.ParseUint(parts[1], 16, 63)
		if err != nil {
			return nil, err
		}
		if n == 0 { // the last one. Then come more headers, usually none, and an empty line
			in.limited.N = longestHead
			_, err = in.ReadMIMEHeader()
			return body.Bytes(), err
		}
		if err = add(int64(n)); err != nil {
			return nil, err
		}
		if _, err = in.line(emptyLine); err != nil {
			return nil, err
		}
	}
}
