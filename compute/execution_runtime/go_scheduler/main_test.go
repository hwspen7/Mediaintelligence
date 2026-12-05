package main

import (
	"fmt"
	"runtime"
	"testing"
)

func TestSchedule(t *testing.T) {
	for n := 0; n <= maxJobs; n++ {
		for slots := 1; slots <= maxSlots; slots++ {
			r := Request{Schema: 1, Slots: slots, Budget: 4}
			for i := 0; i < n; i++ {
				r.Jobs = append(r.Jobs, Job{ID: i, Volume: fmt.Sprint(i % 3), Weight: 1 + i%2})
			}
			waves, err := schedule(r)
			if err != nil { t.Fatal(err) }
			seen := make(map[int]bool)
			for _, wave := range waves {
				cost := 0
				volume := make(map[string]int)
				if len(wave) == 0 || len(wave) > slots { t.Fatal("invalid wave") }
				for _, id := range wave {
					if seen[id] { t.Fatal("duplicate job") }
					seen[id] = true
					j := r.Jobs[id]
					cost += j.Weight
					volume[j.Volume]++
					if volume[j.Volume] > 2 { t.Fatal("volume cap") }
				}
				if cost > r.Budget { t.Fatal("weight budget") }
			}
			if len(seen) != n { t.Fatal("missing job") }
		}
	}
}
func TestRequestedSlotsNotLimitedByPlannerThreads(t *testing.T) {
	previous := runtime.GOMAXPROCS(1)
	defer runtime.GOMAXPROCS(previous)
	r := Request{Schema: 1, Slots: 4, Budget: 4}
	for i := 0; i < 4; i++ {
		r.Jobs = append(r.Jobs, Job{ID: i, Volume: fmt.Sprint(i), Weight: 1})
	}
	waves, err := schedule(r)
	if err != nil || len(waves) != 1 || len(waves[0]) != 4 {
		t.Fatalf("expected four native worker slots despite GOMAXPROCS=1, got %v, %v", waves, err)
	}
}
func TestInvalidRequests(t *testing.T) {
	for _, r := range []Request{
		{Schema: 2, Slots: 2, Budget: 4},
		{Schema: 1, Slots: 9, Budget: 4},
		{Schema: 1, Slots: 2, Budget: 1},
		{Schema: 1, Slots: 2, Budget: 4, Jobs: []Job{{ID: 0, Volume: "a", Weight: 0}}},
		{Schema: 1, Slots: 2, Budget: 4, Jobs: []Job{{ID: 0, Volume: "a", Weight: 1}, {ID: 0, Volume: "b", Weight: 2}}},
	} {
		if _, err := schedule(r); err == nil { t.Fatal("invalid request accepted") }
	}
}
