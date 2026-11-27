#pragma once

#include <stdint.h>

#include <cronus/imu.h>

#define FUSION_6AXIS 0u
#define FUSION_9AXIS 1u
#define FUSION_MAG_BUF 64u

struct fusion {
  float q[4];
  float gyro_bias[3];
  float acc_offset[3];
  float acc_gain[3];
  float mag_offset[3];
  float mag_matrix[3][3];
  float mag_radius;
  float mag_reject_s;
  uint8_t mode;
  uint8_t aligned;
  uint8_t gyro_cal;
  uint8_t mag_cal;
  uint8_t mag_ellipsoid;
  uint8_t yaw_aligned;
  uint8_t acal_active;
  uint8_t acal_have;
  uint32_t still_n;
  float still_g_mean[3];
  float still_g_m2[3];
  float still_a_mean[3];
  float still_a_m2[3];
  float acal_best[6];
  float acal_pose[6][3];
  float mag_buf[FUSION_MAG_BUF][3];
  uint32_t mag_count;
  uint32_t mag_head;
  uint32_t mag_since_fit;
  float mag_last[3];
};

void fusion_init(struct fusion*, uint8_t mode);
int fusion_set_accel_cal(struct fusion* f, const float offset[3], const float scale[3]);
void fusion_accel_cal_start(struct fusion* f);
int fusion_accel_cal_finish(struct fusion* f, float offset[3], float scale[3]);
void fusion_update(struct fusion* f, const struct imu_sample* s, float dt);
void fusion_euler(const struct fusion* f, float* roll, float* pitch, float* yaw);
