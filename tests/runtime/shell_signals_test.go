package interp_test

import (
	"bytes"
	"context"
	"errors"
	"strings"
	"testing"

	"mvdan.cc/sh/v3/interp"
	"mvdan.cc/sh/v3/syntax"
)

func TestMosaicInvocationSignals(t *testing.T) {
	cases := []struct {
		name, script, want string
		signal             int
		status             interp.ExitStatus
	}{
		{"interrupt cleanup", `trap 'echo cleanup; exit 7' INT; trap 'echo end' EXIT; send; echo wrong`, "cleanup\nend\n", 2, 7},
		{"terminate cleanup", `trap 'echo cleanup; exit 9' TERM; send; echo wrong`, "cleanup\n", 15, 9},
		{"ignored", `trap '' INT; send; echo alive`, "alive\n", 2, 0},
		{"restored default", `trap '' INT; trap - INT; send; echo wrong`, "", 2, 130},
		{"continued", `trap 'echo signal' SIGINT; send; echo alive`, "signal\nalive\n", 2, 0},
		{"exit only", `trap 'echo done' EXIT INT TERM; echo alive`, "alive\ndone\n", 0, 0},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			var output bytes.Buffer
			pending := 0
			runner, err := interp.New(interp.StdIO(nil, &output, &output), interp.ExecHandlers(func(next interp.ExecHandlerFunc) interp.ExecHandlerFunc {
				return func(ctx context.Context, args []string) error {
					if len(args) == 1 && args[0] == "send" {
						pending = tc.signal
						return nil
					}
					return next(ctx, args)
				}
			}))
			if err != nil {
				t.Fatal(err)
			}
			runner.SignalPoll = func() int { n := pending; pending = 0; return n }
			script, err := syntax.NewParser().Parse(strings.NewReader(tc.script), "test")
			if err != nil {
				t.Fatal(err)
			}
			err = runner.Run(context.Background(), script)
			var status interp.ExitStatus
			if err != nil && !errors.As(err, &status) {
				t.Fatal(err)
			}
			if status != tc.status || output.String() != tc.want {
				t.Fatalf("status=%d output=%q; want %d %q", status, output.String(), tc.status, tc.want)
			}
		})
	}
}
