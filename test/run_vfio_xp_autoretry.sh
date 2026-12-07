#!/usr/bin/env bash
set -euo pipefail
trap '' HUP

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT_DIR"

NVX_RUN_LOG="${NVX_SERIAL_LOG:-$ROOT_DIR/test_logs/xp_v2_$(date +%Y%m%d-%H%M%S).log}"
ln -sfn "$NVX_RUN_LOG" "$ROOT_DIR/vm_serial.log"
touch "$NVX_RUN_LOG"

MAX_RETRIES="${MAX_RETRIES:-10}"
if ! [[ "$MAX_RETRIES" =~ ^[0-9]+$ ]]; then
    echo "Error: MAX_RETRIES must be a positive integer (got '$MAX_RETRIES')." >&2
    exit 2
fi
if [ "$MAX_RETRIES" -lt 5 ]; then
    echo "Requested MAX_RETRIES=$MAX_RETRIES is below the required minimum; using 5."
    MAX_RETRIES=5
fi
BOOT_TIMEOUT="${BOOT_TIMEOUT:-35}"
NVX_SHUTDOWN_TIMEOUT="${NVX_SHUTDOWN_TIMEOUT:-180}"
NVX_SOFT_SHUTDOWN_ONLY="${NVX_SOFT_SHUTDOWN_ONLY:-0}"
NVX_INIT_ONLY_HOLD="${NVX_INIT_ONLY_HOLD:-0}"
NVX_RETRY_EVERY_BOOT="${NVX_RETRY_EVERY_BOOT:-0}"
if ! [[ "$NVX_INIT_ONLY_HOLD" =~ ^[0-9]+$ ]]; then
    echo "Error: NVX_INIT_ONLY_HOLD must be a non-negative integer (got '$NVX_INIT_ONLY_HOLD')." >&2
    exit 2
fi
if [[ "$NVX_RETRY_EVERY_BOOT" != 0 && "$NVX_RETRY_EVERY_BOOT" != 1 ]]; then
    echo "Error: NVX_RETRY_EVERY_BOOT must be 0 or 1 (got '$NVX_RETRY_EVERY_BOOT')." >&2
    exit 2
fi
if [[ "$NVX_SOFT_SHUTDOWN_ONLY" != 0 && "$NVX_SOFT_SHUTDOWN_ONLY" != 1 ]]; then
    echo "Error: NVX_SOFT_SHUTDOWN_ONLY must be 0 or 1 (got '$NVX_SOFT_SHUTDOWN_ONLY')." >&2
    exit 2
fi

echo "=========================================================="
echo " Starting Windows XP x64 VFIO Runner with Auto-Retry"
echo " Serial log: $NVX_RUN_LOG"
echo " Max retries: $MAX_RETRIES | Boot detection timeout: ${BOOT_TIMEOUT}s | Shutdown grace: ${NVX_SHUTDOWN_TIMEOUT}s"
echo "=========================================================="

attempt=1
while [ "$attempt" -le "$MAX_RETRIES" ]; do
    echo "==> [Attempt $attempt/$MAX_RETRIES] Launching Windows XP VM..."
    > "$NVX_RUN_LOG"

    # Start VM in background
    NVX_SERIAL_LOG="$NVX_RUN_LOG" "$SCRIPT_DIR/run_vfio_vm.sh" < /dev/null &
    VM_PID=$!

    # Watch for serial progress
    booted=0
    for i in $(seq 1 "$BOOT_TIMEOUT"); do
        sleep 1
        if ! kill -0 "$VM_PID" 2>/dev/null; then
            echo "--> QEMU process exited on attempt $attempt."
            break
        fi

        # Inject a few early Enter events through QEMU's monitor so the guest
        # can pass a boot/login prompt before miniport serial logging starts.
        if [ "$i" -ge 8 ] && [ "$i" -le 24 ] && [ $((i % 8)) -eq 0 ]; then
            echo "sendkey ret" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock \
                2>/dev/null || true
        fi

        if grep -q "NVX" "$NVX_RUN_LOG" 2>/dev/null || \
           grep -q "Miniport" "$NVX_RUN_LOG" 2>/dev/null; then
            echo "==> Boot confirmed! Windows XP kernel/driver is actively booting."
            booted=1
            break
        fi
    done

    if [ "$booted" -eq 1 ]; then
        echo "==> Driver activity confirmed (PID $VM_PID). Monitoring session..."

        # PC samples help locate guest execution hotspots; per-thread host CPU
        # deltas distinguish active vCPUs from an apparent guest-side stall.
        PC_SAMPLE_LOG="${NVX_RUN_LOG%.log}.pc.log"
        "$SCRIPT_DIR/sample_qemu_pc.sh" "$VM_PID" "$PC_SAMPLE_LOG" \
            > /dev/null 2>&1 &
        PC_SAMPLER_PID=$!
        echo "==> QEMU PC/host-CPU samples: $PC_SAMPLE_LOG"

        # Monitor loop for test completion or timeout, then soft powerdown
        if [ "${NVX_RUN_3DMARK:-0}" = "1" ]; then
            TEST_TIMEOUT="${NVX_TEST_TIMEOUT:-1200}"
        else
            TEST_TIMEOUT="${NVX_TEST_TIMEOUT:-240}"
        fi
        NVX_REBIND_RESTART=0
        for s in $(seq 1 "$TEST_TIMEOUT"); do
            sleep 1
            if ! kill -0 "$VM_PID" 2>/dev/null; then
                break
            fi

            if grep -Fq '[NVX_REBIND_REBOOT]' "$NVX_RUN_LOG" 2>/dev/null; then
                NVX_REBIND_RESTART=1
                echo "==> Driver rebind requested a guest reboot; waiting for QEMU to exit for autoretry."
                for reboot_s in $(seq 1 "${NVX_REBIND_REBOOT_TIMEOUT:-60}"); do
                    kill -0 "$VM_PID" 2>/dev/null || break
                    sleep 1
                done
                break
            fi

            if grep -Fq '[NVX_ACCEL_TESTS_DEFERRED]' "$NVX_RUN_LOG" 2>/dev/null; then
                if [ "$NVX_INIT_ONLY_HOLD" -gt 0 ]; then
                    echo "==> Acceleration suite deferred; holding guest for ${NVX_INIT_ONLY_HOLD}s for display observation."
                    sleep "$NVX_INIT_ONLY_HOLD"
                fi
                echo "==> Acceleration suite deferred; requesting soft ACPI powerdown after init-only boot."
                echo "system_powerdown" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
                sleep 5
                break
            fi

            # Send Enter key at key startup points to ensure automated logon
            if [ "$s" -ge 8 ] && [ "$s" -le 24 ] && [ $((s % 4)) -eq 0 ] &&
               ! grep -Fq '[NVX_TEST_SUITE_START]' "$NVX_RUN_LOG" 2>/dev/null; then
                echo "sendkey ret" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
            fi

            if grep -Eq "ALL_BENCHMARKS_FINISHED|\\[NVX_3D_RAPID_RESULT\\]" "$NVX_RUN_LOG" 2>/dev/null; then
                if [ "${NVX_KEEP_RUNNING:-0}" = "1" ]; then
                    echo "==> Benchmarks completed. NVX_KEEP_RUNNING=1: Keeping VM alive for RDP/observation..."
                    while true; do sleep 60; done
                fi
                if grep -Fq "[NVX_3D_RAPID_RESULT]" "$NVX_RUN_LOG" 2>/dev/null; then
                    echo "==> Focused 3D test completed. Sending soft ACPI powerdown..."
                else
                    echo "==> All benchmarks completed! Sending soft ACPI powerdown..."
                fi
                echo "system_powerdown" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
                sleep 5
                break
            fi

            # WGL context creation can stall before the application emits a
            # completion marker. Stop promptly once the miniport confirms the
            # same run has wedged its CE queue instead of leaving the guest
            # attached to the physical display for the full timeout.
            if grep -q 'NVX \[COPY-Q\]: submit timeout' "$NVX_RUN_LOG" 2>/dev/null; then
                echo "==> GPU queue timeout detected; requesting soft ACPI powerdown."
                echo "system_powerdown" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
                sleep 5
                break
            fi

            # Allow the ICD enough time to initialize on slower XP boots.
            NVX_DESKTOP_TIMEOUT="${NVX_DESKTOP_TIMEOUT:-180}"
            if [ "${NVX_KEEP_RUNNING:-0}" != "1" ] && [ "${NVX_KEEP_VM_RUNNING:-0}" != "1" ] && \
               [ "${NVX_RUN_3DMARK:-0}" != "1" ] && \
               [ "$s" -ge "$NVX_DESKTOP_TIMEOUT" ] && \
               grep -q "GPU solid fill" "$NVX_RUN_LOG" 2>/dev/null; then
                echo "==> Desktop active session completed ($s s; limit ${NVX_DESKTOP_TIMEOUT}s). Sending soft ACPI powerdown..."
                echo "system_powerdown" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
                sleep 6
                break
            fi
        done

        # A VFIO guest must only be stopped through its ACPI power button.
        # If the guest ignores that request, keep QEMU attached for manual
        # recovery instead of terminating the VM from the host.
        if [ "${NVX_KEEP_RUNNING:-0}" = "1" ] || [ "${NVX_KEEP_VM_RUNNING:-0}" = "1" ]; then
            echo "==> NVX_KEEP_RUNNING=1: Keeping VM alive indefinitely for RDP/observation..."
            while kill -0 "$VM_PID" 2>/dev/null; do sleep 60; done
        fi

        if kill -0 "$VM_PID" 2>/dev/null; then
            echo "system_powerdown" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
            echo "==> Waiting up to ${NVX_SHUTDOWN_TIMEOUT}s for guest ACPI shutdown."
            for shutdown_s in $(seq 1 "$NVX_SHUTDOWN_TIMEOUT"); do
                kill -0 "$VM_PID" 2>/dev/null || break
                sleep 1
            done
            if kill -0 "$VM_PID" 2>/dev/null && [ "$NVX_SOFT_SHUTDOWN_ONLY" = 1 ]; then
                echo "==> Still waiting for ACPI shutdown (soft-only mode; no forced QEMU exit)."
                while kill -0 "$VM_PID" 2>/dev/null; do sleep 1; done
            elif kill -0 "$VM_PID" 2>/dev/null; then
                echo "==> Guest did not stop after the ACPI grace period; forcing VM off through the QEMU monitor."
                echo "quit" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
            fi
            wait "$VM_PID" || true
        fi

        if kill -0 "$PC_SAMPLER_PID" 2>/dev/null; then
            kill -TERM "$PC_SAMPLER_PID" 2>/dev/null || true
            wait "$PC_SAMPLER_PID" 2>/dev/null || true
        fi
        wait "$VM_PID" || true
        echo "==> Windows XP session completed."
        ATTEMPT_LOG="${NVX_RUN_LOG%.log}.attempt${attempt}.log"
        cp "$NVX_RUN_LOG" "$ATTEMPT_LOG"
        echo "==> Saved attempt log: $ATTEMPT_LOG"
        # A serial-producing guest run is useful evidence even when the guest
        # shuts down normally or requests a rebind reboot. Only retry boots
        # that produced no serial output at all.
        if [ ! -s "$NVX_RUN_LOG" ] && [ "$attempt" -lt "$MAX_RETRIES" ]; then
            attempt=$((attempt + 1))
            continue
        fi
        exit 0
    else
        echo "==> No serial activity within ${BOOT_TIMEOUT}s; collecting QEMU state."
        QEMU_STATE_LOG="${NVX_RUN_LOG%.log}.qemu.log"
        { echo "info status"; echo "info pci"; } |
            socat - UNIX-CONNECT:/tmp/qemu-monitor.sock \
            > "$QEMU_STATE_LOG" 2>&1 || true
        echo "system_powerdown" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock \
            2>/dev/null || true
        if kill -0 "$VM_PID" 2>/dev/null; then
            echo "==> Waiting up to ${NVX_SHUTDOWN_TIMEOUT}s for guest ACPI shutdown."
            for shutdown_s in $(seq 1 "$NVX_SHUTDOWN_TIMEOUT"); do
                kill -0 "$VM_PID" 2>/dev/null || break
                sleep 1
            done
            if kill -0 "$VM_PID" 2>/dev/null && [ "$NVX_SOFT_SHUTDOWN_ONLY" = 1 ]; then
                echo "==> Still waiting for ACPI shutdown (soft-only mode; no forced QEMU exit)."
                while kill -0 "$VM_PID" 2>/dev/null; do sleep 1; done
            elif kill -0 "$VM_PID" 2>/dev/null; then
                echo "==> Guest did not stop after the ACPI grace period; forcing VM off through the QEMU monitor."
                echo "quit" | socat - UNIX-CONNECT:/tmp/qemu-monitor.sock 2>/dev/null || true
            fi
            wait "$VM_PID" || true
        fi
        echo "==> QEMU state log: $QEMU_STATE_LOG"
        if [ -s "$NVX_RUN_LOG" ]; then
            echo "==> Serial output was produced; not retrying this guest run."
            ATTEMPT_LOG="${NVX_RUN_LOG%.log}.attempt${attempt}.log"
            cp "$NVX_RUN_LOG" "$ATTEMPT_LOG"
            echo "==> Saved attempt log: $ATTEMPT_LOG"
            exit 0
        fi
        sleep 3
    fi

    attempt=$((attempt + 1))
done

echo "Error: Exceeded max retries without successful boot." >&2
exit 1
