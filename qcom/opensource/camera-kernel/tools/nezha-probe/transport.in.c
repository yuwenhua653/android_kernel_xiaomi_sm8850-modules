#include "checks.h"

#define I2C_MASTER 1
#define CCI_MASTER 2
#define I2C_REG_DATA_MAX 8192
#define MSM_CCI_I2C_READ 1
#define VIDIOC_MSM_CCI_CFG 2
#define CAM_MEM_ZALLOC(n, flags) calloc(1, (n))
#define CAM_MEM_FREE(ptr) free(ptr)
enum camera_sensor_i2c_type {
    CAMERA_SENSOR_I2C_TYPE_INVALID, CAMERA_SENSOR_I2C_TYPE_BYTE,
    CAMERA_SENSOR_I2C_TYPE_WORD, CAMERA_SENSOR_I2C_TYPE_3B,
    CAMERA_SENSOR_I2C_TYPE_DWORD, CAMERA_SENSOR_I2C_TYPE_MAX
};
struct cam_cci_ctrl {
    int status, cmd;
    bool is_probing;
    void *cci_info;
    struct { struct { u32 addr, addr_type, data_type, num_byte; unsigned char *data; } cci_i2c_read_cfg; } cfg;
};
struct cam_sensor_cci_client { void *cci_subdev; int sid; };
struct camera_io_master {
    int master_type;
    struct cam_sensor_cci_client *cci_client;
    struct { struct { int addr; } *i2c_client; } *qup_client;
};
struct cam_camera_slave_info { u32 sensor_id, sensor_id_reg_addr; };
struct sensor_data { struct cam_camera_slave_info slave_info; };
struct cam_sensor_ctrl_t {
    struct sensor_data *sensordata;
    struct camera_io_master io_master_info;
    enum camera_sensor_i2c_type sensor_probe_addr_type, sensor_probe_data_type;
    int probe_sensor_slave_addr, hw_no_ops;
    struct { int index; } soc_info;
    const char *sensor_name;
};
static int direct_rc, controller_rc, calls;
static bool probe_flag;
static unsigned char reply[4] = {0x50, 0x58, 0xf1, 0x20};
static int cam_cci_client_ops(void *sd, int cmd, struct cam_cci_ctrl *ctrl) {
    ++calls;
    CHECK(ctrl->is_probing == probe_flag);
    if (!direct_rc && !controller_rc) {
        CHECK(ctrl->cfg.cci_i2c_read_cfg.num_byte <= sizeof(reply));
        memcpy(ctrl->cfg.cci_i2c_read_cfg.data, reply, ctrl->cfg.cci_i2c_read_cfg.num_byte);
    }
    ctrl->status = controller_rc;
    return direct_rc;
}
/* DRIVER cci cam_cci_i2c_read */
/* DRIVER cci cam_camera_cci_i2c_read_seq */
static int camera_io_dev_read(struct camera_io_master *io, u32 reg, u32 *value,
                              int addr_type, int data_type, bool probe) {
    return cam_cci_i2c_read(io->cci_client, reg, value, addr_type, data_type, probe);
}
static u32 cam_sensor_id_by_mask(struct cam_sensor_ctrl_t *ctrl, u32 value) { return value; }
/* DRIVER sensor cam_sensor_match_id */

int main(void) {
    struct cam_sensor_cci_client client = {0};
    struct sensor_data data = {{0x5058, 0x300a}};
    struct cam_sensor_ctrl_t sensor = {0};
    unsigned char bytes[2] = {0x99, 0x88};
    u32 word = 0;
    sensor.sensordata = &data;
    sensor.io_master_info.master_type = CCI_MASTER;
    sensor.io_master_info.cci_client = &client;
    sensor.sensor_probe_addr_type = sensor.sensor_probe_data_type = CAMERA_SENSOR_I2C_TYPE_WORD;
    probe_flag = true;
    CHECK(cam_sensor_match_id(&sensor) == 0);
    data.slave_info.sensor_id = 0x1234;
    CHECK(cam_sensor_match_id(&sensor) == -ENODEV);
    direct_rc = -EAGAIN;
    CHECK(cam_sensor_match_id(&sensor) == -EAGAIN);
    direct_rc = 0; controller_rc = -EIO;
    CHECK(cam_sensor_match_id(&sensor) == -EIO);
    CHECK(cam_cci_i2c_read(&client, 0, &word, 2, 2, true) == -EIO && word == 0);
    probe_flag = false;
    CHECK(cam_camera_cci_i2c_read_seq(&client, 0, bytes, 2, 1, 2) == -EIO);
    CHECK(bytes[0] == 0x99 && bytes[1] == 0x88);
    controller_rc = 0;
    CHECK(cam_camera_cci_i2c_read_seq(&client, 0, bytes, 2, 1, 2) == 0);
    CHECK(bytes[0] == 0x50 && bytes[1] == 0x58);
    reply[0] = 0xf2;
    CHECK(cam_cci_i2c_read(&client, 0, &word, 2, 4, false) == 0 && word == 0xf258f120u);
    calls = 0; sensor.hw_no_ops = 1;
    CHECK(cam_sensor_match_id(&sensor) == 0 && calls == 0);
    CHECK(cam_sensor_match_id(NULL) == -EINVAL);
    puts("CCI reads and sensor ID: 10 scenarios");
    return 0;
}
