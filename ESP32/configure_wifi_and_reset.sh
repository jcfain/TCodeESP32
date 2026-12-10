#!/usr/bin/bash
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 ]]; then
    echo "Usage: $0 <ssid> <password> [serial_port]"
    echo "Example: $0 MyWifi MyPass123 /dev/ttyUSB0"
    exit 1
fi

SSID="$1"
PASSWORD="$2"
PORT="${3:-}"
BAUD=115200
COMMAND_TIMEOUT=5
IP_TIMEOUT=30

# USB ids that can be a TCode controller, best first: Espressif native
# USB-serial/JTAG (SR6PCB, SSR1PCB V2), then the USB-UART bridges on dev
# boards and the SSR1PCB V1. Anything else on the bus (a headset, another
# vendor's dev board, a phone) is ignored rather than guessed at.
KNOWN_USB_IDS=(
    "303a:1001" "303a:0002"                           # Espressif USB JTAG/serial, USB CDC
    "10c4:ea60" "10c4:ea70"                           # Silicon Labs CP210x
    "1a86:7523" "1a86:55d4"                           # WCH CH340 / CH9102
    "0403:6001" "0403:6010" "0403:6014" "0403:6015"   # FTDI
)

# Print "vid:pid product" for a tty name (ttyACM2), or fail if it is not USB.
usb_id_of() {
    local dev
    dev=$(readlink -f "/sys/class/tty/$1/device" 2>/dev/null) || return 1
    while [[ -n "$dev" && "$dev" != "/" && ! -f "$dev/idVendor" ]]; do
        dev=$(dirname "$dev")
    done
    [[ -f "$dev/idVendor" ]] || return 1
    printf '%s:%s %s\n' "$(cat "$dev/idVendor")" "$(cat "$dev/idProduct")" "$(cat "$dev/product" 2>/dev/null || echo '?')"
}

pick_port() {
    if [[ -n "$PORT" ]]; then
        if [[ ! -e "$PORT" ]]; then
            echo "Serial port not found: $PORT" >&2
            exit 1
        fi
        echo "$PORT"
        return
    fi

    local -a found=()
    local tty id rank i
    for tty in /sys/class/tty/ttyUSB* /sys/class/tty/ttyACM*; do
        [[ -e "$tty" ]] || continue
        tty=${tty##*/}
        id=$(usb_id_of "$tty") || continue
        rank=""
        for i in "${!KNOWN_USB_IDS[@]}"; do
            if [[ "${id%% *}" == "${KNOWN_USB_IDS[$i]}" ]]; then
                rank=$i
                break
            fi
        done
        if [[ -z "$rank" ]]; then
            echo "Ignoring /dev/$tty ($id): not an ESP32 serial interface" >&2
            continue
        fi
        found+=("$(printf '%02d' "$rank")|/dev/$tty|$id")
    done

    if (( ${#found[@]} == 0 )); then
        echo "No ESP32 serial port found. Pass one explicitly as the third argument." >&2
        exit 1
    fi

    local -a ranked
    mapfile -t ranked < <(printf '%s\n' "${found[@]}" | sort)
    local best_rank="${ranked[0]%%|*}"
    local -a ties=()
    local entry
    for entry in "${ranked[@]}"; do
        [[ "${entry%%|*}" == "$best_rank" ]] && ties+=("$entry")
    done
    if (( ${#ties[@]} > 1 )); then
        echo "More than one ESP32 board is connected; pass the right port as the third argument:" >&2
        for entry in "${ties[@]}"; do
            echo "  ${entry#*|}" | sed 's/|/  /' >&2
        done
        exit 1
    fi
    if (( ${#ranked[@]} > 1 )); then
        echo "Other ESP32-class ports present (lower priority):" >&2
        for entry in "${ranked[@]:1}"; do
            echo "  ${entry#*|}" | sed 's/|/  /' >&2
        done
    fi
    entry="${ranked[0]#*|}"
    echo "Detected ${entry%%|*}: ${entry#*|}" >&2
    echo "${entry%%|*}"
}

PORT="$(pick_port)"

echo "Using serial port: $PORT"
echo "Baud: $BAUD"

stty -F "$PORT" "$BAUD" cs8 -cstopb -parenb -ixon -ixoff -echo -hupcl
exec 3<> "$PORT"

send_cmd() {
    local cmd="$1"
    local display="${2:-$1}"
    echo "Sending: $display"
    printf '%s\r\n' "$cmd" >&3
}

read_until() {
    local timeout="$1"
    shift
    local pattern_count="$1"
    shift

    local patterns=()
    local i
    for ((i=0; i<pattern_count; i++)); do
        patterns+=("$1")
        shift
    done

    local deadline=$((SECONDS + timeout))
    local line
    while (( SECONDS < deadline )); do
        if IFS= read -r -t 0.2 line <&3; then
            line="${line%$'\r'}"
            [[ -z "$line" ]] && continue
            echo "< $line"

            if [[ "$line" =~ Unknown\ command|Unknown\ save\ command|Invalid\ command|Invalid\ value|Error ]]; then
                echo "Device reported an error: $line" >&2
                return 2
            fi

            if (( ${#patterns[@]} == 0 )); then
                continue
            fi

            for pat in "${patterns[@]}"; do
                if [[ "$line" =~ $pat ]]; then
                    return 0
                fi
            done
        fi
    done

    return 1
}

extract_ip_from_line() {
    local line="$1"
    if [[ "$line" =~ IP[[:space:]]Address:[[:space:]]([0-9]{1,3}(\.[0-9]{1,3}){3}) ]]; then
        echo "${BASH_REMATCH[1]}"
        return 0
    fi
    if [[ "$line" =~ WiFi[[:space:]]connected:[[:space:]]([0-9]{1,3}(\.[0-9]{1,3}){3}) ]]; then
        echo "${BASH_REMATCH[1]}"
        return 0
    fi
    if [[ "$line" =~ Captive[[:space:]]portal[[:space:]]IP:[[:space:]]([0-9]{1,3}(\.[0-9]{1,3}){3}) ]]; then
        echo "${BASH_REMATCH[1]}"
        return 0
    fi
    return 1
}

read_until 1 0 || true

send_cmd "#wifi-ssid:$SSID" "#wifi-ssid:<ssid>"
if ! read_until "$COMMAND_TIMEOUT" 2 "Wifi SSID changed to:" "Restart is required after save"; then
    echo "Missing confirmation for #wifi-ssid." >&2
    exit 1
fi

send_cmd "#wifi-pass:$PASSWORD" "#wifi-pass:<password>"
if ! read_until "$COMMAND_TIMEOUT" 2 "Wifi password changed to a value of" "Restart is required after save"; then
    echo "Missing confirmation for #wifi-pass." >&2
    exit 1
fi

send_cmd '$save'
if ! read_until "$COMMAND_TIMEOUT" 1 "Settings saved!"; then
    echo "Missing confirmation for \$save." >&2
    exit 1
fi

send_cmd "#restart"
echo "Waiting for device to reboot and report Wi-Fi IP..."

deadline=$((SECONDS + IP_TIMEOUT))
DEVICE_IP=""
next_query=0
while (( SECONDS < deadline )); do
    if (( SECONDS >= next_query )); then
        send_cmd "#ip"
        next_query=$((SECONDS + 2))
    fi

    if IFS= read -r -t 0.2 line <&3; then
        line="${line%$'\r'}"
        [[ -z "$line" ]] && continue
        echo "< $line"

        candidate_ip=""
        if candidate_ip="$(extract_ip_from_line "$line")"; then
            if [[ "$candidate_ip" != "0.0.0.0" ]]; then
                DEVICE_IP="$candidate_ip"
                break
            fi
        fi
    fi
done

if [[ -z "$DEVICE_IP" ]]; then
    echo "Did not detect device IP in serial logs within timeout." >&2
    exit 1
fi

echo "Device IP: $DEVICE_IP"
echo "Done. Validation passed and device restart completed."
