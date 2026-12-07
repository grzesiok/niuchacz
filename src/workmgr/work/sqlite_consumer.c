/*
 * src/work/sqlite_consumer.c
 * SQLite Database Pipeline Consumer Work Implementation (ANSI C)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netinet/ether.h>
#include <netinet/ip.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <netinet/tcp.h>
#include <netinet/udp.h>
#include <netinet/ip_icmp.h>

#include <sqlite3.h>
#include "workmgr/workmgr.h"
#include "algorithms/queue/queue.h"
#include <libconfig.h>
#include "database/database.h"

#define SQLITE_CONSUMER_BUFFER_SIZE 65535

static int i_sqlite_consumer_fetch_id_callback(void *param, void *stmt)
{
    int64_t *out_id = (int64_t *)param;
    *out_id = (int64_t)sqlite3_column_int64((sqlite3_stmt *)stmt, 0);
    return 0;
}

static int64_t i_sqlite_consumer_resolve_eth_id(database_t *db, struct timeval ts, const char *mac_str)
{
    int64_t eth_id = -1;

    db_exec_query(db, "SELECT eth_id FROM eth WHERE eth_addr = ?;", 1,
                  i_sqlite_consumer_fetch_id_callback, &eth_id,
                  DB_BIND_TEXT, mac_str);

        if (eth_id == -1)
        {
        db_exec(db, "INSERT INTO eth(eth_addr) VALUES (?);", 1,
            DB_BIND_TEXT, mac_str);

        db_exec_query(db, "SELECT last_insert_rowid();", 0,
                  i_sqlite_consumer_fetch_id_callback, &eth_id);
        }

    return eth_id;
}

static int64_t i_sqlite_consumer_resolve_ip_id(database_t *db, struct timeval ts, const char *ip_str)
{
    int64_t ip_id = -1;

    db_exec_query(db, "SELECT ip_id FROM ip WHERE ip_addr = ?;", 1,
                  i_sqlite_consumer_fetch_id_callback, &ip_id,
                  DB_BIND_TEXT, ip_str);

        if (ip_id == -1)
        {
        db_exec(db, "INSERT INTO ip(ip_addr) VALUES (?);", 1,
            DB_BIND_TEXT, ip_str);

        db_exec_query(db, "SELECT last_insert_rowid();", 0,
                  i_sqlite_consumer_fetch_id_callback, &ip_id);
        }

    return ip_id;
}

static int i_sqlite_consumer_analyze_packet(database_t *db, struct timeval ts, const void *packet_data, size_t data_size)
{
    if (db == NULL || packet_data == NULL || data_size < sizeof(struct ether_header))
    {
        return -1;
    }

    const struct ether_header *eth = (const struct ether_header *)packet_data;

    char src_mac_str[18];
    char dst_mac_str[18];

    snprintf(src_mac_str, sizeof(src_mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             eth->ether_shost[0], eth->ether_shost[1], eth->ether_shost[2],
             eth->ether_shost[3], eth->ether_shost[4], eth->ether_shost[5]);
    snprintf(dst_mac_str, sizeof(dst_mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             eth->ether_dhost[0], eth->ether_dhost[1], eth->ether_dhost[2],
             eth->ether_dhost[3], eth->ether_dhost[4], eth->ether_dhost[5]);

    uint16_t ether_type = ntohs(eth->ether_type);
    if (ether_type != ETHERTYPE_IP)
    {
        return 0;
    }

    size_t ip_offset = sizeof(struct ether_header);
    if (data_size < ip_offset + sizeof(struct iphdr))
    {
        return -1;
    }

    const struct iphdr *ip = (const struct iphdr *)((uintptr_t)packet_data + ip_offset);
    struct in_addr src_addr = {.s_addr = ip->saddr};
    struct in_addr dst_addr = {.s_addr = ip->daddr};

    char src_ip_str[INET_ADDRSTRLEN];
    char dst_ip_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &src_addr, src_ip_str, sizeof(src_ip_str));
    inet_ntop(AF_INET, &dst_addr, dst_ip_str, sizeof(dst_ip_str));

    size_t ip_header_len = ip->ihl * 4;
    size_t payload_offset = ip_offset + ip_header_len;

    int64_t eth_src_id = i_sqlite_consumer_resolve_eth_id(db, ts, src_mac_str);
    int64_t eth_dst_id = i_sqlite_consumer_resolve_eth_id(db, ts, dst_mac_str);
    int64_t ip_src_id = i_sqlite_consumer_resolve_ip_id(db, ts, src_ip_str);
    int64_t ip_dst_id = i_sqlite_consumer_resolve_ip_id(db, ts, dst_ip_str);

    int status = 0;
    int txn_started = 0;

    /* Try to batch packet + protocol inserts in a transaction to reduce lock contention */
    if (db_txn_begin(db) == 0) {
        txn_started = 1;
    }

    status = db_exec(db, "INSERT INTO packets (ts_sec, ts_usec, eth_src_id, eth_dst_id, eth_type, "
                         "ip_vhl, ip_tos, ip_len, ip_id, ip_off, ip_ttl, ip_p, ip_sum, "
                         "ip_src_id, ip_dst_id) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
                         15,
                         DB_BIND_INT64, (uint64_t)ts.tv_sec,
                         DB_BIND_INT, (int)ts.tv_usec,
                         DB_BIND_INT64, (uint64_t)eth_src_id,
                         DB_BIND_INT64, (uint64_t)eth_dst_id,
                         DB_BIND_INT, (int)ether_type,
                         DB_BIND_INT, (int)((ip->version << 4) | ip->ihl),
                         DB_BIND_INT, (int)ip->tos,
                         DB_BIND_INT, (int)ntohs(ip->tot_len),
                         DB_BIND_INT, (int)ntohs(ip->id),
                         DB_BIND_INT, (int)ntohs(ip->frag_off),
                         DB_BIND_INT, (int)ip->ttl,
                         DB_BIND_INT, (int)ip->protocol,
                         DB_BIND_INT, (int)ntohs(ip->check),
                         DB_BIND_INT64, (uint64_t)ip_src_id,
                         DB_BIND_INT64, (uint64_t)ip_dst_id);

    /* No payload stored; parsed L4 below and inserted into protocol tables */

    /* retrieve packet_id for protocol table references */
    int64_t packet_id = -1;
    db_exec_query(db, "SELECT last_insert_rowid();", 0, i_sqlite_consumer_fetch_id_callback, &packet_id);

    /* parse L4 headers and insert into protocol tables when possible */
    if (packet_id != -1) {
        const uint8_t *l4 = (const uint8_t *)packet_data + payload_offset;
        size_t l4_len = (data_size > payload_offset) ? (data_size - payload_offset) : 0;

        if (ip->protocol == IPPROTO_TCP && l4_len >= 20) {
            uint16_t sport = ntohs(*(const uint16_t *)(l4 + 0));
            uint16_t dport = ntohs(*(const uint16_t *)(l4 + 2));
            uint32_t seq = ntohl(*(const uint32_t *)(l4 + 4));
            uint32_t ack = ntohl(*(const uint32_t *)(l4 + 8));
            uint8_t data_off = (l4[12] >> 4) & 0x0F;
            uint8_t flags = l4[13];
            uint16_t window = ntohs(*(const uint16_t *)(l4 + 14));

                {
                int rc = db_exec(db, "INSERT INTO tcp (packet_id, sport, dport, seq_num, ack_num, flags, window) VALUES (?, ?, ?, ?, ?, ?, ?);", 7,
                    DB_BIND_INT64, (uint64_t)packet_id,
                    DB_BIND_INT, (int)sport,
                    DB_BIND_INT, (int)dport,
                    DB_BIND_INT64, (uint64_t)seq,
                    DB_BIND_INT64, (uint64_t)ack,
                    DB_BIND_INT, (int)flags,
                    DB_BIND_INT, (int)window);
                if (rc != 0) status = rc;
                }

            /* If DNS over TCP (port 53) could be parsed later when needed */
        }

        if (ip->protocol == IPPROTO_UDP && l4_len >= 8) {
            uint16_t sport = ntohs(*(const uint16_t *)(l4 + 0));
            uint16_t dport = ntohs(*(const uint16_t *)(l4 + 2));
            uint16_t ulen = ntohs(*(const uint16_t *)(l4 + 4));

                {
                int rc = db_exec(db, "INSERT INTO udp (packet_id, sport, dport, udp_len) VALUES (?, ?, ?, ?);", 4,
                    DB_BIND_INT64, (uint64_t)packet_id,
                    DB_BIND_INT, (int)sport,
                    DB_BIND_INT, (int)dport,
                    DB_BIND_INT, (int)ulen);
                if (rc != 0) status = rc;
                }

            /* Basic DNS parse for UDP (port 53) */
            if (sport == 53 || dport == 53) {
                const uint8_t *dns = l4 + 8;
                size_t dns_len = (l4_len >= 8) ? (l4_len - 8) : 0;
                if (dns_len >= 12) {
                    uint16_t qdcount = ntohs(*(const uint16_t *)(dns + 4));
                    uint16_t ancount = ntohs(*(const uint16_t *)(dns + 6));
                    uint16_t flags = ntohs(*(const uint16_t *)(dns + 2));
                    int qr = (flags >> 15) & 0x1;
                    int opcode = (flags >> 11) & 0x0F;
                    int rcode = flags & 0x0F;

                    /* parse first question qname (if present) */
                    const uint8_t *p = dns + 12;
                    const uint8_t *end = dns + dns_len;
                    char qname_buf[256];
                    size_t qn = 0;
                    if (qdcount > 0) {
                        while (p < end && *p != 0 && qn + 1 < sizeof(qname_buf)) {
                            uint8_t lablen = *p++;
                            if (lablen == 0 || p + lablen > end) break;
                            if (qn != 0 && qn + 1 < sizeof(qname_buf)) qname_buf[qn++] = '.';
                            if (qn + lablen < sizeof(qname_buf)) {
                                memcpy(&qname_buf[qn], p, lablen);
                                qn += lablen;
                            }
                            p += lablen;
                        }
                        if (qn < sizeof(qname_buf)) qname_buf[qn] = '\0';
                        else qname_buf[0] = '\0';

                        /* qtype field follows the terminating zero (ensure bounds) */
                        if (p + 3 < end) {
                            uint16_t qtype = ntohs(*(const uint16_t *)(p + 1));
                                {
                                int rc = db_exec(db, "INSERT INTO dns (packet_id, qr, opcode, rcode, qname, qtype, ancount) VALUES (?, ?, ?, ?, ?, ?, ?);", 7,
                                    DB_BIND_INT64, (uint64_t)packet_id,
                                    DB_BIND_INT, qr,
                                    DB_BIND_INT, opcode,
                                    DB_BIND_INT, rcode,
                                    DB_BIND_TEXT, qname_buf,
                                    DB_BIND_INT, (int)qtype,
                                    DB_BIND_INT, (int)ancount);
                                if (rc != 0) status = rc;
                                }
                        }
                    }
                }
            }
        }

        if (ip->protocol == IPPROTO_ICMP && l4_len >= 4) {
            uint8_t icmp_type = *(const uint8_t *)( (const uint8_t*)packet_data + payload_offset );
            uint8_t icmp_code = *(const uint8_t *)( (const uint8_t*)packet_data + payload_offset + 1 );
                {
                int rc = db_exec(db, "INSERT INTO icmp (packet_id, icmp_type, icmp_code) VALUES (?, ?, ?);", 3,
                    DB_BIND_INT64, (uint64_t)packet_id,
                    DB_BIND_INT, (int)icmp_type,
                    DB_BIND_INT, (int)icmp_code);
                if (rc != 0) status = rc;
                }
        }
    }

    /* Commit or rollback transaction if we started one */
    if (txn_started) {
        if (status == 0) {
            if (db_txn_commit(db) != 0) {
                db_txn_rollback(db);
                return -1;
            }
        } else {
            db_txn_rollback(db);
            return -1;
        }
    }

    return (status == 0) ? 0 : -1;
}

static void i_sqlite_consumer_setup(void *raw_ctx)
{
    WorkContext_t *ctx = (WorkContext_t *)raw_ctx;
    if (!ctx || !ctx->custom_config)
    {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Work configuration section missing.\n");
        exit(EXIT_FAILURE);
    }

    /* Expect custom_config to be a config_setting_t* pointing to works.sqlite_consumer */
    config_setting_t *setting = (config_setting_t *)ctx->custom_config;
    const char *db_filename = NULL;
    if (config_setting_lookup_string(setting, "database_file", &db_filename) == CONFIG_FALSE || db_filename == NULL || db_filename[0] == '\0')
    {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] 'database_file' not set in work config.\n");
        exit(EXIT_FAILURE);
    }

    printf("[SQLITE_CONSUMER] Initializing worker node bound to storage backend: %s\n", db_filename);

    /* Open database and store handle in local state */
    database_t *db = NULL;
    if (db_open("SQLC", db_filename, &db) != 0)
    {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to open database '%s'.\n", db_filename);
        exit(EXIT_FAILURE);
    }

    /* Ensure required schema exists: eth, ip, packets and protocol tables. Create if missing. */
    const char *create_eth =
        "CREATE TABLE IF NOT EXISTS eth ("
        "eth_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "ts_sec INTEGER, ts_usec INTEGER,"
        "eth_addr TEXT UNIQUE, activeflag INTEGER"
        ");";

    const char *create_ip =
        "CREATE TABLE IF NOT EXISTS ip ("
        "ip_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "ip_addr TEXT UNIQUE"
        ");";

    const char *create_packets =
        "CREATE TABLE IF NOT EXISTS packets ("
        "packet_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "ts_sec INTEGER, ts_usec INTEGER,"
        "eth_src_id INTEGER, eth_dst_id INTEGER, eth_type INTEGER,"
        "ip_vhl INTEGER, ip_tos INTEGER, ip_len INTEGER, ip_id INTEGER, ip_off INTEGER,"
        "ip_ttl INTEGER, ip_p INTEGER, ip_sum INTEGER,"
        "ip_src_id INTEGER, ip_dst_id INTEGER,"
        "FOREIGN KEY(eth_src_id) REFERENCES eth(eth_id) ON DELETE SET NULL,"
        "FOREIGN KEY(eth_dst_id) REFERENCES eth(eth_id) ON DELETE SET NULL,"
        "FOREIGN KEY(ip_src_id) REFERENCES ip(ip_id) ON DELETE SET NULL,"
        "FOREIGN KEY(ip_dst_id) REFERENCES ip(ip_id) ON DELETE SET NULL"
        ");";

    const char *create_tcp =
        "CREATE TABLE IF NOT EXISTS tcp ("
        "tcp_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "packet_id INTEGER UNIQUE, sport INTEGER, dport INTEGER, seq_num INTEGER, ack_num INTEGER, flags INTEGER, window INTEGER,"
        "FOREIGN KEY(packet_id) REFERENCES packets(packet_id) ON DELETE CASCADE"
        ");";

    const char *create_udp =
        "CREATE TABLE IF NOT EXISTS udp ("
        "udp_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "packet_id INTEGER UNIQUE, sport INTEGER, dport INTEGER, udp_len INTEGER,"
        "FOREIGN KEY(packet_id) REFERENCES packets(packet_id) ON DELETE CASCADE"
        ");";

    const char *create_icmp =
        "CREATE TABLE IF NOT EXISTS icmp ("
        "icmp_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "packet_id INTEGER UNIQUE, icmp_type INTEGER, icmp_code INTEGER,"
        "FOREIGN KEY(packet_id) REFERENCES packets(packet_id) ON DELETE CASCADE"
        ");";

    const char *create_dns =
        "CREATE TABLE IF NOT EXISTS dns ("
        "dns_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "packet_id INTEGER UNIQUE, qr INTEGER, opcode INTEGER, rcode INTEGER, qname TEXT, qtype INTEGER, ancount INTEGER,"
        "FOREIGN KEY(packet_id) REFERENCES packets(packet_id) ON DELETE CASCADE"
        ");";

    /* Indexes to improve lookup performance */
    const char *create_idx_packets_ts =
        "CREATE INDEX IF NOT EXISTS idx_packets_ts ON packets(ts_sec, ts_usec);";
    const char *create_idx_packets_ips =
        "CREATE INDEX IF NOT EXISTS idx_packets_ips ON packets(ip_src_id, ip_dst_id);";
    const char *create_idx_packets_proto =
        "CREATE INDEX IF NOT EXISTS idx_packets_proto ON packets(ip_p);";
    const char *create_idx_eth_addr =
        "CREATE INDEX IF NOT EXISTS idx_eth_addr ON eth(eth_addr);";
    const char *create_idx_ip_addr =
        "CREATE INDEX IF NOT EXISTS idx_ip_addr ON ip(ip_addr);";

    if (db_exec(db, create_eth, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'eth' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }

    if (db_exec(db, create_ip, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'ip' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }

    if (db_exec(db, create_packets, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'packets' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }

    /* Create protocol-specific tables */
    if (db_exec(db, create_tcp, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'tcp' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }
    if (db_exec(db, create_udp, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'udp' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }
    if (db_exec(db, create_icmp, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'icmp' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }
    if (db_exec(db, create_dns, 0) != 0) {
        fprintf(stderr, "[SQLITE_CONSUMER][FATAL] Failed to ensure 'dns' table: %s\n", db_get_errmsg(db));
        db_close(db);
        exit(EXIT_FAILURE);
    }

    /* Create helpful indexes (best-effort) */
    db_exec(db, create_idx_packets_ts, 0);
    db_exec(db, create_idx_packets_ips, 0);
    db_exec(db, create_idx_packets_proto, 0);
    db_exec(db, create_idx_eth_addr, 0);
    db_exec(db, create_idx_ip_addr, 0);

    /* Replace custom_config with our local db handle state for the child */
    ctx->custom_config = (void *)db;

    /* Increment consumer metrics registration maps across the active shared queue */
    queue_consumer_new(ctx->pipeline);
}

static void i_sqlite_consumer_run_loop(void *raw_ctx)
{
    WorkContext_t *ctx = (WorkContext_t *)raw_ctx;
    void *local_msg = NULL;

    while (1)
    {
        /* Read packets out of the process-shared queue segment (blocks while empty) */
        int read_bytes = queue_read(ctx->pipeline, &local_msg, NULL);

        if (read_bytes == QUEUE_RET_DESTROYING)
        {
            printf("[SQLITE_CONSUMER] Termination requested by parent node. Retracting worker allocation scopes.\n");
            break;
        }

        if (read_bytes > 0)
        {
            database_t *db = (database_t *)ctx->custom_config;
            if (db != NULL)
            {
                struct timeval ts;
                gettimeofday(&ts, NULL);
                int status = i_sqlite_consumer_analyze_packet(db, ts, local_msg, (size_t)read_bytes);
                if (status != 0)
                {
                    /* prepare a short hex prefix for debugging */
                    size_t prefix_len = (size_t)read_bytes;
                    if (prefix_len > 32)
                        prefix_len = 32;
                    char hex_prefix[65];
                    size_t hp = 0;
                    if (local_msg != NULL && prefix_len > 0)
                    {
                        const unsigned char *b = (const unsigned char *)local_msg;
                        for (size_t i = 0; i < prefix_len && hp + 2 < sizeof(hex_prefix); i++)
                        {
                            snprintf(&hex_prefix[hp], 3, "%02x", b[i]);
                            hp += 2;
                        }
                    }
                    hex_prefix[hp] = '\0';

                    fprintf(stderr, "[SQLITE_CONSUMER][WARN] Failed to store packet payload in SQLite (status=%d, bytes=%d, errmsg=\"%s\", prefix=%s)\n",
                            status, read_bytes, db_get_errmsg(db), (hp > 0) ? hex_prefix : "");
                }
            }
            free(local_msg);
            local_msg = NULL;
        }
    }

    /* local_msg is freed after processing each entry */
}

static void i_sqlite_consumer_teardown(void *raw_ctx)
{
    WorkContext_t *ctx = (WorkContext_t *)raw_ctx;
    if (!ctx)
        return;
    printf("[SQLITE_CONSUMER] Database pipeline workspace detached safely.\n");
    /* Close and free database handle if present */
    database_t *db = (database_t *)ctx->custom_config;
    if (db)
        db_close(db);
    queue_consumer_free(ctx->pipeline);
}

/* Public global registration descriptor reference used inside main.c */
WorkDescriptor_t sqlite_consumer_work = {
    .work_type_name = "SQLITE_CONSUMER",
    .config_name = "sqlite_consumer",
    .work_setup = i_sqlite_consumer_setup,
    .work_run_loop = i_sqlite_consumer_run_loop,
    .work_teardown = i_sqlite_consumer_teardown};