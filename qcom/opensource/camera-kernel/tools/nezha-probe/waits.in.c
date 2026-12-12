#include "checks.h"

#define CCI_MASTER 1
#define I2C_COMPARE_MISMATCH 1
struct cam_eeprom_map_t {
    u32 valid_size, addr, addr_type, data, data_type, delay;
};
struct cam_eeprom_memory_map_t {
    struct cam_eeprom_map_t page, pageen, poll, mem;
    u32 saddr;
    bool page_sw_delay;
};
struct cam_eeprom_memory_block_t {
    struct cam_eeprom_memory_map_t *map;
    u32 num_map;
    uint8_t *mapdata;
    u32 num_data;
};
struct cam_sensor_i2c_reg_array { u32 reg_addr, reg_data, delay; };
struct cam_sensor_i2c_reg_setting {
    struct cam_sensor_i2c_reg_array *reg_setting;
    u32 size, addr_type, data_type;
    uint16_t delay;
};
struct cam_eeprom_soc_private { struct { int slave_addr; } i2c_info; };
struct camera_io_master { int master_type; };
struct cam_eeprom_ctrl_t {
    struct { int index; void *soc_private; } soc_info;
    struct camera_io_master io_master_info;
};
static int writes, host_delay[3], bus_delay[3], initial_poll, extra_reads, ready_after;
static int sequence_reads;
static void usleep_range(int a, int b) { CHECK(a == 1000 && b == 1200); }
static int cam_eeprom_update_i2c_info(void *ctrl, void *info) { return 0; }
static int camera_io_dev_write(void *io, struct cam_sensor_i2c_reg_setting *s) {
    CHECK(writes < 3);
    host_delay[writes] = s->delay;
    bus_delay[writes++] = s->reg_setting->delay;
    return 0;
}
static int camera_io_dev_poll(void *io, int addr, int val, int mask, int at, int dt, int time) {
    return initial_poll;
}
static int camera_io_dev_read(void *io, int addr, u32 *data, int at, int dt, bool probe) {
    ++extra_reads;
    if (ready_after < 0)
        return -EIO;
    *data = extra_reads == ready_after ? 1 : 0xff;
    return 0;
}
static int camera_io_dev_read_seq(void *io, int addr, uint8_t *data, int at, int dt, int size) {
    ++sequence_reads;
    memset(data, 0x45, size);
    return 0;
}

/* DRIVER eeprom cam_nezha_tele_poll_retry */
/* DRIVER eeprom cam_eeprom_read_memory */

static void run_case(int slot, int poll, int ready, int expected, int expected_reads) {
    struct cam_eeprom_soc_private soc = {0};
    struct cam_eeprom_ctrl_t ctrl = { {slot, &soc}, {CCI_MASTER} };
    struct cam_eeprom_memory_map_t map[4] = {0};
    uint8_t value = 0;
    struct cam_eeprom_memory_block_t block = {map, 4, &value, 1};
    map[0].page.valid_size = 1;
    map[0].page.delay = 10;
    map[0].page_sw_delay = true;
    map[1].page.valid_size = 1;
    map[1].page.delay = 70;
    map[2].poll.valid_size = 1;
    map[2].poll.addr = 5;
    map[2].poll.data = 1;
    map[3].mem.valid_size = 1;
    writes = extra_reads = sequence_reads = 0;
    initial_poll = poll;
    ready_after = ready;
    CHECK(cam_eeprom_read_memory(&ctrl, &block) == expected);
    CHECK(writes == 2);
    CHECK(host_delay[0] == (CONFIG_TARGET_PRODUCT_NEZHA ? 10 : 0));
    CHECK(bus_delay[0] == (CONFIG_TARGET_PRODUCT_NEZHA ? 0 : 10));
    CHECK(host_delay[1] == 0 && bus_delay[1] == 70);
    CHECK(extra_reads == expected_reads);
    CHECK(value == (expected ? 0 : 0x45) && sequence_reads == (expected ? 0 : 1));
}
int main(void) {
    int slot;
    for (slot = 0; slot < 4; ++slot) {
        run_case(slot, 0, 0, 0, 0);
        run_case(slot, -EIO, 0, -EIO, 0);
        run_case(slot, 1, 0, -ETIMEDOUT, CONFIG_TARGET_PRODUCT_NEZHA && slot == 3 ? 40 : 0);
    }
    if (CONFIG_TARGET_PRODUCT_NEZHA) {
        run_case(3, 1, 3, 0, 3);
        run_case(3, 1, -1, -EIO, 1);
    }
    printf("EEPROM delays and polling: %d scenarios (nezha=%d)\n",
           CONFIG_TARGET_PRODUCT_NEZHA ? 14 : 12, CONFIG_TARGET_PRODUCT_NEZHA);
    return 0;
}
