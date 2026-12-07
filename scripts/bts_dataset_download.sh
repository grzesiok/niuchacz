#!/bin/bash

# --- CONFIGURATION ---
if [ -z "$1" ]; then
    echo "Usage: $0 <target_folder>"
    echo "Example: $0 /mnt/data/bts_flights"
    exit 1
fi

TARGET_DIR="${1%/}"
START_YEAR=1987
CURRENT_YEAR=$(date +%Y)
CURRENT_MONTH=$(date +%-m)
BASE_URL="https://transtats.bts.gov/PREZIP"
FILE_PREFIX="On_Time_Reporting_Carrier_On_Time_Performance_1987_present"
LOG_FILE="${TARGET_DIR}/sync_report.log"
USER_AGENT="Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36"
# ---------------------

mkdir -p "$TARGET_DIR"
echo "=== BTS Sync & Validation Report ($(date)) ===" > "$LOG_FILE"

echo "Validating existing files in: $TARGET_DIR..."

missing_count=0
corrupt_count=0
downloaded_count=0
true_404_count=0

for year in $(seq $START_YEAR $CURRENT_YEAR); do
    for month in $(seq 1 12); do
        if [ "$year" -eq 1987 ] && [ "$month" -lt 10 ]; then
            continue
        fi

        if [ "$year" -eq "$CURRENT_YEAR" ] && [ "$month" -gt "$CURRENT_MONTH" ]; then
            break
        fi

        FILENAME="${FILE_PREFIX}_${year}_${month}.zip"
        FILEPATH="${TARGET_DIR}/${FILENAME}"
        URL="${BASE_URL}/${FILENAME}"
        NEED_DOWNLOAD=false

        # 1. Validate local file existence and zip integrity
        if [ ! -f "$FILEPATH" ]; then
            echo "[MISSING] $FILENAME" | tee -a "$LOG_FILE"
            NEED_DOWNLOAD=true
            ((missing_count++))
        elif ! unzip -tq "$FILEPATH" >/dev/null 2>&1; then
            echo "[CORRUPT] $FILENAME (removing broken archive)" | tee -a "$LOG_FILE"
            rm -f "$FILEPATH"
            NEED_DOWNLOAD=true
            ((corrupt_count++))
        fi

        # 2. Download with retries & backoff for transient server drops
        if [ "$NEED_DOWNLOAD" = true ]; then
            echo "   -> Attempting download: $FILENAME..."
            
            # --tries=5 --waitretry=10: retries up to 5 times with up to 10s backoff on timeouts/5xx
            # --retry-connrefused: retries if BTS temporarily drops connections
            # --timeout=30: prevents hanging indefinitely on stalled sockets
            wget --user-agent="$USER_AGENT" \
                 --tries=5 \
                 --waitretry=10 \
                 --retry-connrefused \
                 --timeout=30 \
                 -q --show-progress \
                 -P "$TARGET_DIR" "$URL"
            WGET_EXIT=$?

            if [ $WGET_EXIT -eq 0 ] && unzip -tq "$FILEPATH" >/dev/null 2>&1; then
                echo "   -> [SUCCESS] Downloaded & verified $FILENAME" >> "$LOG_FILE"
                ((downloaded_count++))
            elif [ $WGET_EXIT -eq 8 ]; then
                # Exit code 8 in wget specifically means Server Error (404 Not Found / 403)
                echo "   -> [404 / NOT ON SERVER] $FILENAME does not exist in PREZIP" | tee -a "$LOG_FILE"
                rm -f "$FILEPATH"
                ((true_404_count++))
            else
                echo "   -> [TIMEOUT / ERROR] Failed after 5 retries (exit code $WGET_EXIT) for $FILENAME" | tee -a "$LOG_FILE"
                rm -f "$FILEPATH"
            fi

            # 2-second pause between downloads to avoid triggering rate-limits
            sleep 2
        fi
    done
done

echo ""
echo "Validation & Sync Complete!"
echo "Missing files checked:  $missing_count"
echo "Corrupt files fixed:    $corrupt_count"
echo "New files downloaded:   $downloaded_count"
echo "True 404 (not in dir):  $true_404_count"
echo "Full report saved to:   $LOG_FILE"