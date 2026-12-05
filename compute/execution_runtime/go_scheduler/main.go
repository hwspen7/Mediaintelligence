// The scheduler receives only opaque job IDs and resource weights.
// It has no media paths, file access, or subprocess authority.
package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
)

const maxJobs = 64
const maxSlots = 8

type Job struct {
	ID     int    `json:"id"`
	Volume string `json:"volume"`
	Weight int    `json:"weight"`
}
type Request struct {
	Schema int   `json:"schema"`
	Slots  int   `json:"slots"`
	Budget int   `json:"budget"`
	Jobs   []Job `json:"jobs"`
}
type Reply struct {
	Schema int     `json:"schema"`
	Waves  [][]int `json:"waves"`
	Error  string  `json:"error,omitempty"`
}

func schedule(r Request) ([][]int, error) {
	if r.Schema != 1 || r.Slots < 1 || r.Slots > maxSlots || r.Budget < 2 || r.Budget > 16 || len(r.Jobs) > maxJobs {
		return nil, fmt.Errorf("invalid resource envelope")
	}
	seen := make(map[int]bool, len(r.Jobs))
	for _, j := range r.Jobs {
		if j.ID < 0 || j.ID >= len(r.Jobs) || seen[j.ID] || len(j.Volume) == 0 || len(j.Volume) > 128 || j.Weight < 1 || j.Weight > 2 {
			return nil, fmt.Errorf("invalid task")
		}
		seen[j.ID] = true
	}
	// The caller sets the process admission limit using the available memory
	// and CPU count. GOMAXPROCS only limits this planner's own Go threads and
	// must not silently reduce the native worker concurrency it is planning.
	slots := r.Slots
	left := append([]Job(nil), r.Jobs...)
	waves := make([][]int, 0)
	for len(left) > 0 {
		wave := make([]int, 0, slots)
		next := make([]Job, 0, len(left))
		volume := make(map[string]int)
		cost := 0
		// Stable FIFO among eligible jobs. Limit each logical volume to two
		// active jobs; AV jobs consume twice the image resource weight.
		for _, j := range left {
			if len(wave) < slots && cost+j.Weight <= r.Budget && volume[j.Volume] < 2 {
				wave = append(wave, j.ID)
				volume[j.Volume]++
				cost += j.Weight
			} else {
				next = append(next, j)
			}
		}
		if len(wave) == 0 {
			return nil, fmt.Errorf("no scheduling progress")
		}
		waves = append(waves, wave)
		left = next
	}
	return waves, nil
}

func main() {
	in := bufio.NewScanner(os.Stdin)
	in.Buffer(make([]byte, 4096), 65536)
	out := bufio.NewWriter(os.Stdout)
	for in.Scan() {
		r := Request{}
		reply := Reply{Schema: 1}
		if err := json.Unmarshal(in.Bytes(), &r); err != nil {
			reply.Error = "invalid JSON"
		} else {
			waves, err := schedule(r)
			if err != nil {
				reply.Error = err.Error()
			} else {
				reply.Waves = waves
			}
		}
		if err := json.NewEncoder(out).Encode(reply); err != nil {
			os.Exit(2)
		}
		if err := out.Flush(); err != nil {
			os.Exit(2)
		}
	}
	if in.Err() != nil {
		os.Exit(2)
	}
}
