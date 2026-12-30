// Command standin takes the panel's place while there is no board. It accepts reports on this
// computer only, checks them and prints them.
package main

import (
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"net/http"
	"os"

	"tokentanks/reporter/internal/standin"
)

func main() {
	addr := flag.String("addr", "127.0.0.1:8788", "address to listen on")
	config := flag.String("config", "", "the reporter's config.json, for the device key")
	flag.Parse()
	var c struct{ Key string }
	b, err := os.ReadFile(*config)
	if err != nil || json.Unmarshal(b, &c) != nil || c.Key == "" {
		log.Fatal("standin: give -config a config.json with a key")
	}
	fmt.Println("Stand-in panel on", *addr)
	log.Fatal(http.ListenAndServe(*addr, standin.Handler(c.Key, os.Stdout)))
}
