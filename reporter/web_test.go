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
	"math/rand/v2"
	"net"
	"net/http"
	"os"
	"os/exec"
	"reflect"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"
)

// panelThat stands in for the panel on 127.0.0.1, with the key "k". It reads the request of each connection. Except for the
// proof, what follows is up to the test.
func panelThat(t *testing.T, answers func(conn net.Conn, request string)) (address string) {
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { listener.Close() })
	go func() {
		for {
			conn, err := listener.Accept()
			if err != nil {
				return
			}
			go func() {
				defer conn.Close()
				conn.SetDeadline(time.Now().Add(time.Minute)) // so that nothing stays when a test fails
				var text strings.Builder
				r, err := http.ReadRequest(bufio.NewReader(io.TeeReader(conn, &text)))
				if err != nil {
					t.Errorf("a damaged request arrived: %q: %v", &text, err)
					return
				}
				body, _ := io.ReadAll(r.Body)
				if r.URL.Path == "/api/v1/proof" {
					status, answer := proveTo(body, "k")
					fmt.Fprintf(conn, "HTTP/1.1 %d OK\r\nContent-Length: %d\r\n\r\n%s", status, len(answer), answer)
					return
				}
				answers(conn, text.String())
			}()
		}
	}()
	return "http://" + listener.Addr().String()
}

// stayOpen waits until the reporter ends the connection.
func stayOpen(conn net.Conn) { io.Copy(io.Discard, conn) }

const wish = `{"proof":"7"}`

var goodAnswers = []struct {
	text    string
	status  int
	body    string
	byClose bool // only the end of the connection ends the body
}{
	{"HTTP/1.1 204 No Content\r\n\r\n", 204, "", false},
	{"HTTP/1.1 204 No Content\r\nContent-Type: text/html\r\nContent-Length: 0\r\n\r\n", 204, "", false}, // the panel's words
	{"HTTP/1.1 204 No Content\r\nTransfer-Encoding: chunked\r\n\r\n", 204, "", false},                   // never has a body
	{"HTTP/1.1 304 Not Modified\r\nContent-Length: 13\r\n\r\n", 304, "", false},                         // this one neither
	{"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 13\r\n\r\n" + wish, 200, wish, false},
	{"HTTP/1.1 200 OK\r\ncOnTeNt-LENGTH:\t13 \r\nContent-Length: 13\r\n\r\n" + wish, 200, wish, false},
	{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n6\r\n{\"proo\r\n7\r\nf\":\"7\"}\r\n0\r\n\r\n", 200, wish, false},
	{"HTTP/1.1 200 OK\r\nContent-Length: 3\r\ntransfer-encoding: Chunked\r\n\r\n00D;a=\"b\"\r\n" + wish + "\r\n0 ;c\r\nX: y\r\n\r\n", 200, wish, false},
	{"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nX: y\r\n\r\nHTTP/1.1 200\r\nContent-Length: 13\r\n\r\n" + wish, 200, wish, false},
	{"HTTP/1.1 404 Not Found\r\nContent-Length: 6\r\n\r\nNo URI", 404, "No URI", false},
	{"HTTP/1.0 200 OK\r\n\r\n" + wish, 200, wish, true},
}

// In one piece and byte by byte. The panel keeps its connection open, so the reporter has to see the end of an answer by itself.
func TestCompleteAnswers(t *testing.T) {
	t.Parallel()
	for _, a := range goodAnswers {
		for _, piece := range []int{len(a.text), 1} {
			panel := panelThat(t, func(conn net.Conn, _ string) {
				for i := 0; i < len(a.text); i += piece {
					io.WriteString(conn, a.text[i:i+piece])
					time.Sleep(time.Millisecond) // otherwise several could arrive together
				}
				if !a.byClose {
					stayOpen(conn)
				}
			})
			start := time.Now()
			status, body, err := exchange(context.Background(), panel, []byte("{}"), 4096)
			if err != nil || status != a.status || string(body) != a.body || time.Since(start) > sendTimeout-time.Second {
				t.Errorf("%q, %d at a time: got %d, %q, %v after %v", a.text, piece, status, body, err, time.Since(start))
			}
		}
	}
}

// Wherever an answer breaks off, it must not pass for a complete one.
func TestCutAnswers(t *testing.T) {
	t.Parallel()
	answers := make(chan string, 1)
	panel := panelThat(t, func(conn net.Conn, _ string) { io.WriteString(conn, <-answers) })
	for _, a := range goodAnswers {
		for n := range len(a.text) {
			if a.byClose && n >= len(a.text)-len(a.body) {
				break // here nobody could notice it
			}
			answers <- a.text[:n]
			if status, body, err := exchange(context.Background(), panel, []byte("{}"), 4096); err == nil {
				t.Errorf("%q passed for %d, %q", a.text[:n], status, body)
			}
		}
	}
}

func TestDamagedAnswers(t *testing.T) {
	t.Parallel()
	answers := make(chan string, 1)
	panel := panelThat(t, func(conn net.Conn, _ string) {
		answer := <-answers
		io.WriteString(conn, answer)
		if answer != "" { // the end of the connection must not be needed to notice the damage
			stayOpen(conn)
		}
	})
	const ok, chunks = "HTTP/1.1 200 OK\r\n", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
	for _, answer := range []string{
		"", "\r\n", "SSH-2.0-OpenSSH_9.6\r\n", "<html>\r\n", "204 No Content\r\n\r\n", "HTTP/2 200 OK\r\n\r\n", "HTTP/1.1\r\n\r\n",
		"HTTP/1.1 2xx OK\r\n\r\n", "HTTP/1.1 20 OK\r\n\r\n", "HTTP/1.1 2004 OK\r\n\r\n", "HTTP/1.1 -20 OK\r\n\r\n", "HTTP/1.1 020 OK\r\n\r\n",
		ok + "hello\r\n\r\n", ok + ": x\r\n\r\n", ok + "X: \x00\r\n\r\n", ok + " X: y\r\n\r\n",
		ok + "Content-Length: x\r\n\r\n", ok + "Content-Length:\r\n\r\n", ok + "Content-Length: -2\r\n\r\n", ok + "Content-Length: +2\r\n\r\n",
		ok + "Content-Length: 2 2\r\n\r\n", ok + "Content-Length: 0x2\r\n\r\n", ok + "Content-Length: 9223372036854775808\r\n\r\n",
		ok + "Content-Length: 0\r\nContent-Length: 2\r\n\r\n", "HTTP/1.1 204 No Content\r\nContent-Length: x\r\n\r\n",
		ok + "Transfer-Encoding: chunked\r\nContent-Length: x\r\n\r\n0\r\n\r\n",
		ok + "Transfer-Encoding: gzip\r\n\r\n", ok + "Transfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n", ok + "Transfer-Encoding:\r\nContent-Length: 0\r\n\r\n",
		ok + "Transfer-Encoding: chunked\r\nTransfer-Encoding: gzip\r\n\r\n0\r\n\r\n",
		chunks + "\r\n", chunks + "x\r\n", chunks + "-2\r\n", chunks + "+2\r\n", chunks + "0x2\r\n", chunks + ";a\r\n", chunks + "2 2\r\n",
		chunks + "8000000000000000\r\n", chunks + "10000000000000002\r\nok\r\n0\r\n\r\n", // too large for a number of 64 bits
		chunks + "2;a\rb\r\nok\r\n0\r\n\r\n", chunks + "1\r\nok\r\n0\r\n\r\n", chunks + "3\r\nok\r\n0\r\n\r\n", chunks + "2\r\nok0\r\n\r\n", chunks + "2\nok\n0\n\n", chunks + "0\r\nhello\r\n\r\n",
	} {
		answers <- answer
		start := time.Now()
		status, body, err := exchange(context.Background(), panel, []byte("{}"), 4096)
		if err == nil || time.Since(start) > sendTimeout-time.Second {
			t.Errorf("%q: got %d, %q, %v after %v", answer, status, body, err, time.Since(start))
		}
	}
}

// Damage by chance, always the same: whatever comes, the program must live on, and must not see more in it than net/http does.
// (net/http is stricter in two rare cases that this damage does not reach: chunks from HTTP/1.0, and lines after the last
// chunk that end without a \r. Both do no harm.)
func TestDamageByChance(t *testing.T) {
	const letters = "\r\n\t :;,0123456789abcdefABCDEFx-+\x00\xff"
	r := rand.New(rand.NewPCG(1, 2))
	good := 0
	for range 100_000 {
		text := []byte(goodAnswers[r.IntN(len(goodAnswers))].text)
		for range 1 + r.IntN(3) {
			from := r.IntN(len(text))
			to := min(from+1+r.IntN(8), len(text))
			switch r.IntN(4) {
			case 0:
				text[from] = letters[r.IntN(len(letters))]
			case 1:
				text = slices.Insert(text, from, letters[r.IntN(len(letters))])
			case 2:
				text = append(slices.Delete(text, from, to), ' ') // so that something is left
			case 3:
				text = slices.Insert(text, from, bytes.Clone(text[from:to])...)
			}
		}
		status, body, err := newIncoming(bytes.NewReader(text)).answer(4096)
		if err != nil || bytes.Contains(text, []byte(" ;")) || bytes.Contains(text, []byte("\t;")) { // these spaces are allowed, but net/http differs
			continue
		}
		good++
		in := bufio.NewReader(bytes.NewReader(text))
		want, err := http.ReadResponse(in, nil)
		for err == nil && want.StatusCode < 200 {
			want, err = http.ReadResponse(in, nil)
		}
		if err != nil {
			t.Fatalf("%q passed for %d, %q", text, status, body)
		}
		if b, err := io.ReadAll(want.Body); err != nil || status != want.StatusCode || !bytes.Equal(b, body) {
			t.Fatalf("%q: got %d, %q, want %d, %q, %v", text, status, body, want.StatusCode, b, err)
		}
	}
	if good < 1000 || good > 99_000 {
		t.Errorf("%d of 100000 answers were good, so this test shows nothing", good)
	}
}

func TestLongAnswers(t *testing.T) {
	t.Parallel()
	answers := make(chan string, 1)
	panel := panelThat(t, func(conn net.Conn, _ string) { io.WriteString(conn, "HTTP/1.1 200 OK\r\n"+<-answers) })
	const chunks = "Transfer-Encoding: chunked\r\n\r\n5\r\n01234\r\n"
	for answer, good := range map[string]bool{
		"Content-Length: 10\r\n\r\n0123456789": true, "Content-Length: 11\r\n\r\n0123456789a": false, "Content-Length: 9223372036854775807\r\n\r\n": false,
		chunks + "5\r\n56789\r\n0\r\n\r\n": true, chunks + "6\r\n56789a\r\n0\r\n\r\n": false, chunks + "7fffffffffffffff\r\n": false,
		"\r\n0123456789": true, "\r\n0123456789a": false,
	} {
		answers <- answer
		_, body, err := exchange(context.Background(), panel, nil, 10)
		if good && (err != nil || string(body) != "0123456789") || !good && err != errTooLong {
			t.Errorf("%q: got %q, %v", answer, body, err)
		}
	}
	answers <- "\r\n0123456789"
	if _, body, err := exchange(context.Background(), panel, nil, math.MaxInt64); err != nil || string(body) != "0123456789" {
		t.Errorf("without a limit: got %q, %v", body, err)
	}

	// Another device can have the panel's address. Its long page is no reason to try again and again.
	answers <- "Content-Length: 4097\r\n\r\n" + strings.Repeat("x", 4097)
	if err := post(context.Background(), config{Panel: panel, Key: "k"}, Report{}); err == nil || err.Error() != "unexpected answer from the panel (200)" {
		t.Error(err)
	}
}

// The status counts as soon as it is there, whatever becomes of the rest.
func TestStatusWithoutTheRest(t *testing.T) {
	t.Parallel()
	for status, want := range map[string]error{
		"200 OK": unexpected(200), "500 Internal Server Error": unexpected(500), "409 Conflict": errFull, "422 Unprocessable Content": errOtherWeek,
		"400 Bad Request": errors.New("the panel could not read the report (400)"), "401 Unauthorized": errStranger,
		"502 Bad Gateway": panelIsOff, "503 Service Unavailable": notYet,
	} {
		panel := panelThat(t, func(conn net.Conn, _ string) {
			io.WriteString(conn, "HTTP/1.1 "+status+"\r\nContent-Length: 9\r\n\r\nbroken")
		})
		if err := post(context.Background(), config{Panel: panel, Key: "k"}, Report{}); !reflect.DeepEqual(err, want) {
			t.Errorf("%s: got %v, want %v", status, err, want)
		}
	}
}

// Whatever never ends must not fill the memory: the reporter hangs up.
func TestEndlessAnswers(t *testing.T) {
	t.Parallel()
	const chunks = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
	for _, a := range [][2]string{
		{"", "a"}, {"", "HTTP/1.1 100 Continue\r\n\r\n"}, {"HTTP/1.1 200 OK\r\n", "X: y\r\n"}, {"HTTP/1.1 200 OK\r\nX: ", "y"},
		{"HTTP/1.1 200 OK\r\n\r\n", "a"}, {chunks, "0"}, {chunks + "1;", "a"}, {chunks, "1\r\na\r\n"}, {chunks + "0\r\n", "X: y\r\n"},
	} {
		hungUp := make(chan bool, 1)
		panel := panelThat(t, func(conn net.Conn, _ string) {
			_, err := io.WriteString(conn, a[0])
			for i := 0; i < 1000 && err == nil; i++ { // 100 MB have to do
				_, err = io.WriteString(conn, strings.Repeat(a[1], 100_000/len(a[1])))
			}
			hungUp <- err != nil
		})
		if _, _, err := exchange(context.Background(), panel, []byte("{}"), 4096); err == nil || !<-hungUp {
			t.Errorf("%q and then %q for ever: %v", a[0], a[1], err)
		}
	}
}

// A message gets 5 seconds for everything together, also when a little arrives all the time.
func TestDrippingAnswer(t *testing.T) {
	t.Parallel()
	panel := panelThat(t, func(conn net.Conn, _ string) {
		for _, err := io.WriteString(conn, "HTTP/1.1 204 No Content\r\nX: "); err == nil; _, err = io.WriteString(conn, "y") {
			time.Sleep(100 * time.Millisecond)
		}
	})
	start := time.Now()
	err := post(context.Background(), config{Panel: panel, Key: "k"}, Report{})
	if took := time.Since(start); err != notReached("the panel did not answer within 5 seconds") || took < sendTimeout-100*time.Millisecond || took > sendTimeout+late {
		t.Errorf("err = %v after %v", err, took)
	}
}

// Wherever an answer stops, the panel has 5 seconds to go on. They must not begin again and again, and the words must say so.
func TestStuckAnswers(t *testing.T) {
	t.Parallel()
	const answer = "HTTP/1.1 200 OK\r\nX: y\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nok\r\n0\r\nX: y\r\n\r\n"
	var wg sync.WaitGroup
	for n := range len(answer) {
		panel := panelThat(t, func(conn net.Conn, _ string) {
			io.WriteString(conn, answer[:n])
			stayOpen(conn)
		})
		wg.Go(func() {
			start := time.Now()
			err := fetch(context.Background(), panel, io.Discard, 10)
			if took := time.Since(start); err != notReached("the panel did not answer within 5 seconds") || took > sendTimeout+late {
				t.Errorf("%q: %v after %v", answer[:n], err, took)
			}
		})
	}
	wg.Wait()
}

// The panel does not read a message that is too long for it: it answers and hangs up. (Windows takes a message of any size
// from a program at once, so there this test shows less.)
func TestAnswerBeforeTheEndOfTheMessage(t *testing.T) {
	t.Parallel()
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer listener.Close()
	ctx, cancel := context.WithTimeout(context.Background(), sendTimeout)
	defer cancel()
	go func() {
		if conn, err := listener.Accept(); err == nil {
			defer conn.Close()
			io.WriteString(conn, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n")
			<-ctx.Done()
		}
	}()
	if status, _, err := exchange(ctx, "http://"+listener.Addr().String(), make([]byte, 20<<20), 10); status != 400 || err != nil {
		t.Errorf("got %d, %v", status, err)
	}
}

func TestCancelledRequest(t *testing.T) {
	t.Parallel()
	ctx, cancel := context.WithCancel(context.Background())
	requests := make(chan string, 2)
	panel := panelThat(t, func(conn net.Conn, request string) {
		requests <- request
		cancel()
		stayOpen(conn)
	})
	for _, when := range []string{"in the middle", "before it begins"} {
		start := time.Now()
		if err := post(ctx, config{Panel: panel, Key: "k"}, Report{}); err != notReached("cannot reach the panel") || time.Since(start) > late {
			t.Errorf("cancelled %s: %v after %v", when, err, time.Since(start))
		}
	}
	if len(requests) != 1 {
		t.Errorf("%d requests arrived", len(requests))
	}
	if err := post(ctx, config{Panel: "http://localhost", Key: "k"}, Report{}); err != notReached("cannot reach the panel") {
		t.Errorf("cancelled while it looks for the name: %v", err)
	}
}

func TestRequests(t *testing.T) {
	t.Parallel()
	requests := make(chan string, 1)
	panel := panelThat(t, func(conn net.Conn, request string) {
		requests <- request
		io.WriteString(conn, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}")
	})
	host := "Host: " + strings.TrimPrefix(panel, "http://") + "\r\nConnection: close\r\n"

	_, _, err := tell(context.Background(), config{Panel: panel, Key: "k ", Computer: "c"}, "/api/v1/computer", map[string]int{"v": 1})
	want := "POST /api/v1/computer HTTP/1.1\r\n" + host + "Authorization: Bearer k\r\nContent-Type: application/json\r\nContent-Length: 7\r\n\r\n{\"v\":1}"
	if got := <-requests; got != want || err != nil {
		t.Errorf("%v\ngot  %q\nwant %q", err, got, want)
	}
	err = fetch(context.Background(), panel, io.Discard, 10)
	if got, want := <-requests, "GET / HTTP/1.1\r\n"+host+"\r\n"; got != want || err != nil {
		t.Errorf("%v\ngot  %q\nwant %q", err, got, want)
	}

	// People edit config.json. What they write must not become a line of its own, and nobody may read the key in an error.
	for _, c := range []config{
		{Panel: panel, Key: "secret\r\nX: y"}, {Panel: panel, Key: "secret\n"}, {Panel: panel, Key: "\rsecret"}, {Panel: panel, Key: "secret\x00"},
		{Panel: panel + "/\r\nX: y", Key: "secret"}, {Panel: panel + "\r\nX: y", Key: "secret"}, {Panel: panel + "?\nX: y", Key: "secret"},
		{Panel: strings.Replace(panel, "http:", "https:", 1), Key: "secret"},
	} {
		if err := post(context.Background(), c, Report{}); err == nil || strings.Contains(err.Error(), "secret") || len(requests) != 0 {
			t.Errorf("%q: %v, %d requests arrived", c, err, len(requests))
		}
	}
}

// Each problem has its own words, and the program tries again only where that can help.
func TestAddresses(t *testing.T) {
	t.Parallel()
	closed := panelThat(t, func(net.Conn, string) {}) // takes the message and gives no answer
	for address, want := range map[string]error{
		closed:               notReached("cannot reach the panel"),
		"http://127.0.0.1:1": notReached("cannot reach the panel"), // nobody listens there
		"https://127.0.0.1":  notReached("cannot reach the panel"),
		"http://":            notReached("cannot reach the panel"),
		"http://" + strings.Repeat("a", 64) + ".local": notReached("this computer cannot find the panel by its name; use the IP address that the panel shows"),
		"http://127.0.0.1:x":                           errAddress,
		"http://the panel.local":                       errAddress,
	} {
		if err := post(context.Background(), config{Panel: address, Key: "k"}, Report{}); err != want {
			t.Errorf("%s: got %v, want %v", address, err, want)
		}
	}

	if listener, err := net.Listen("tcp6", "[::1]:0"); err == nil { // the panel has no such address, so nobody may try one
		defer listener.Close()
		go receive(listener, func(string, string, []byte) (int, []byte) { return 204, nil })
		if err := post(context.Background(), config{Panel: "http://" + listener.Addr().String(), Key: "k"}, Report{}); err == nil {
			t.Error("a report was sent over IPv6")
		}
	}
}

func TestFetch(t *testing.T) {
	t.Parallel()
	good := strings.Repeat("a program is much larger than a report ", 2500)
	head := fmt.Sprintf("HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n", len(good))
	chunk := fmt.Sprintf("%x\r\n%s\r\n", len(good)/2, good[:len(good)/2])
	program := func(pieces ...string) string { // 2 seconds between them
		return panelThat(t, func(conn net.Conn, _ string) {
			for i, piece := range pieces {
				if i > 0 {
					time.Sleep(2 * time.Second)
				}
				io.WriteString(conn, piece)
			}
			if pieces[len(pieces)-1] == "stuck" {
				stayOpen(conn)
			}
		})
	}
	for _, tc := range []struct {
		name, address string
		want          error
		took          time.Duration
	}{
		{"all at once", program(head + good), nil, 0},
		{"in chunks", program("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + chunk + chunk + "0\r\n\r\n"), nil, 0},
		{"slow, but never for 5 seconds", program(head, good[:1], good[1:70_000], good[70_000:]), nil, 6 * time.Second},
		{"no end", program(head+good[:70_000], "stuck"), notReached("the panel did not answer within 5 seconds"), 7 * time.Second},
		{"no length and no end", program("HTTP/1.1 200 OK\r\n\r\n"+good[5:], "stuck"), notReached("the panel did not answer within 5 seconds"), 7 * time.Second},
		{"shorter than announced", program(head + good[1:]), notReached("cannot reach the panel"), 0},
		{"too long", program("HTTP/1.1 200 OK\r\nContent-Length: 1000000\r\n\r\n" + good), errTooLong, 0},
		{"unknown there", program("HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n\r\ngood"), unexpected(404), 0},
		{"moved", program("HTTP/1.1 302 Found\r\nLocation: /\r\nContent-Length: 0\r\n\r\n"), unexpected(302), 0},
	} {
		t.Run(tc.name, func(t *testing.T) {
			t.Parallel()
			var got strings.Builder
			start := time.Now()
			err := fetch(context.Background(), tc.address, &got, int64(len(good)))
			if took := time.Since(start); !reflect.DeepEqual(err, tc.want) || took < tc.took || took > tc.took+late {
				t.Errorf("got %v after %v, want %v after %v", err, took, tc.want, tc.took)
			}
			if err == nil && got.String() != good || err != nil && got.Len() > 0 { // nobody may use a part of a program
				t.Errorf("%v, but wrote %d bytes", err, got.Len())
			}
		})
	}

	file, _ := os.Open(os.DevNull)
	file.Close()
	if err := fetch(context.Background(), program(head+good), file, int64(len(good))); !errors.Is(err, os.ErrClosed) {
		t.Errorf("a file that takes nothing: %v", err)
	}
}

// What the status line sends during `check -live`, and what comes from workstations.
// clumsy fails at first, as when the computer has too many files open.
type clumsy struct {
	net.Listener
	failed bool
}

func (c *clumsy) Accept() (net.Conn, error) {
	if !c.failed {
		c.failed = true
		return nil, errors.New("too many open files")
	}
	return c.Listener.Accept()
}

func TestReceive(t *testing.T) {
	t.Parallel()
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	messages, ended := make(chan string, 10), make(chan bool)
	go func() {
		receive(&clumsy{Listener: listener}, func(path, key string, message []byte) (int, []byte) {
			if path == "/api/v1/proof" && key == "" {
				return proveTo(message, "k")
			}
			messages <- path + " " + key + " " + string(message)
			if path == "/api/v1/usage" {
				return 204, nil
			}
			return 200, []byte(wish)
		})
		close(ended)
	}()
	address := listener.Addr().String()
	var broken []net.Conn // they stay open, and must not be in the way of the others
	for _, start := range []string{"", "\r\n\r\n", "GET / HTTP/1.1\r\n\r\n", "POST /api/v1/usage HTTP/1.1\r\nContent-Length: x\r\n\r\n",
		"POST /api/v1/usage HTTP/1.1\r\nContent-Length: 5\r\n\r\nhell", "POST /api/v1/settings HTTP/1.1\r\nContent-Length: 1\r\n\r\n1", "GET /api/v1/usage HTTP/1.1\r\nContent-Length: 1\r\n\r\n1"} {
		conn, err := net.Dial("tcp4", address)
		if err != nil {
			t.Fatal(err)
		}
		defer conn.Close()
		io.WriteString(conn, start)
		broken = append(broken, conn)
	}
	for _, message := range []string{"usage", "computer"} {
		status, answer, err := tell(context.Background(), config{Panel: "http://" + address, Key: "k"}, "/api/v1/"+message, message)
		if want := map[string]string{"usage": "204 ", "computer": "200 " + wish}[message]; fmt.Sprintf("%d %s", status, answer) != want || err != nil {
			t.Errorf("%s: %d %s, %v", message, status, answer, err)
		}
		if got, want := <-messages, fmt.Sprintf("/api/v1/%s k %q", message, message); got != want {
			t.Errorf("got %s, want %s", got, want)
		}
	}
	for i, conn := range broken { // these were not in the way of the others. Now they break off, but the first one stays silent
		if i > 0 {
			conn.(*net.TCPConn).CloseWrite()
		}
		conn.SetReadDeadline(time.Now().Add(2 * sendTimeout))
		if answer, err := io.ReadAll(conn); err != nil || len(answer) != 0 || len(messages) != 0 {
			t.Errorf("a broken message got the answer %q, %v", answer, err)
		}
	}
	listener.Close()
	<-ended
}

// The panel has room for the program for four systems only without these two. They come back unnoticed with a single import.
func TestNoLargePackages(t *testing.T) {
	_, noGo := exec.LookPath("go")
	_, noSource := os.Stat("go.mod")
	if err := cmp.Or(noGo, noSource); err != nil { // for example in the Linux subsystem
		t.Skip(err)
	}
	for _, system := range []string{"windows", "darwin", "linux"} {
		cmd := exec.Command("go", "list", "-deps", ".")
		cmd.Env = append(os.Environ(), "GOOS="+system)
		packages, err := cmd.Output()
		if err != nil {
			t.Fatal(err)
		}
		for _, name := range strings.Fields(string(packages)) {
			if name == "net/http" || name == "crypto/tls" {
				t.Errorf("the program for %s contains %s", system, name)
			}
		}
	}
}
