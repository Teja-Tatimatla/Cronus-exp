#include "cronus/imu.h"
#include <math.h>

#include <cronus/fusion.h>
#include <stdint.h>

#define DEG2RAD         0.0174532925f
#define RAD2DEG         57.2957795f
#define KP_ACC          1.0f
#define KP_MAG          0.5f
#define ACC_REJECT      0.25f
#define MAG_REJECT      0.25f
#define STILL_N         102u
#define STILL_GYRO_VAR  0.10f
#define STILL_ACC_VAR   1.0e-4f
#define STILL_ACC_ERR   0.05f
#define GYRO_BIAS_MAX   10.0f
#define MAG_SCALE       0.02f
#define MAG_GATE        0.25f
#define MAG_MIN_FIT     16u
#define MAG_FIT_EVERY   4u
#define MAG_R_MIN       0.3f
#define MAG_R_MAX       2.0f
#define MAG_FIT_RMS     0.05f
#define MAG_ELL_MIN     32u
#define MAG_ELL_SHAPE   1.5f
#define MAG_HEAD_GATE   0.0871557f
#define MAG_HEAD_AGREE  0.0436194f
#define MAG_RECOVER_S   5.0f
#define JACOBI_SWEEPS   8
#define SOLVE_PIVOT_REL 5.0e-3f
#define ACAL_FACE       0.8660254f
#define ACAL_TILT       0.9961947f
#define ACAL_OFFSET_MAX 0.10f         /* DS Table2: zero-g +/-50 mg board-level, disabled */
#define ACAL_SCALE_ERR  0.05f         /* DS Table 2: sensitivity intial tolerance +/-0.5% component-level, x10 */

static const float WORLD_UP[3] = { 0.0f, 0.0f, 1.0f };
static const float WORLD_NORTH[3] = { 1.0f, 0.0f, 0.0f};

/* Just for printing values to the console */
#define EULER_GIMBAL_SIN 0.9995f

static void still_reset(struct fusion* f);

void fusion_init(struct fusion* f, uint8_t mode) {
  f->q[0] = 1.0f;
  f->q[1] = 0.0f;
  f->q[2] = 0.0f;
  f->q[3] = 0.0f;

  for(int i = 0; i < 3; i++) {
    f->gyro_bias[i] = 0.0f;
    f->acc_offset[i] = 0.0f;
    f->acc_gain[i] = 1.0f;
    f->mag_offset[i] = 0.0f;
    for(int j = 0; j < 3; j++) {
      f->mag_matrix[i][j] = (i == j) ? 1.0f : 0.0f;
    }
    f->mag_last[i] = 0.0f;
  }

  f->mag_radius = 0.0f;
  f->mag_reject_s = 0.0f;
  f->mode = mode;
  f->aligned = 0u;
  f->gyro_cal = 0u;
  f->mag_cal = 0u;
  f->mag_ellipsoid = 0u;
  f->yaw_aligned = 0u;
  f->acal_active = 0u;
  f->acal_have = 0u;

  for(int i = 0; i < 6; i++) {
    f->acal_best[i] = 0.0f;
  }

  f->mag_count = 0u;
  f->mag_head = 0u;
  f->mag_since_fit = 0u;
  still_reset(f);
}

static void still_reset(struct fusion* f) {
  f->still_n = 0u;

  for(int i = 0; i < 3; i++) {
    f->still_g_mean[i] = 0.0f;
    f->still_g_m2[i] = 0.0f;
  }

  for(int i = 0; i < 3; i++) {
    f->still_a_mean[i] = 0.0f;
    f->still_a_m2[i] = 0.0f;
  }
}

static void accel_cal_offer(struct fusion* f, const float m[3]) {
  float mn = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
  if(mn < 0.5f) {
    return;
  }

  int j = 0;
  for(int i = 0; i < 3; i++) {
    if(fabsf(m[i]) > fabsf(m[j])) {
      j = i;
    }
  }

  float axial = fabsf(m[j]);
  uint32_t slot = 2u * (uint32_t)j + (m[j] < 0.0f ? 1u : 0u);
  if(axial < ACAL_FACE * mn || axial <= f->acal_best[slot]) {
    return;
  }

  f->acal_best[slot] = axial;
  for(int i = 0; i < 3; i++) {
    f->acal_pose[slot][i] = m[i];
  }

  f->acal_have |= (uint8_t)(1u << slot);
}

static void still_update(struct fusion* f, const float g[3], const float a[3]) {
  f->still_n++;
  float inv = 1.0f / (float)f->still_n;

  for(int i = 0; i < 3; i++) {
    float d = g[i] - f->still_g_mean[i];
    f->still_g_mean[i] += d * inv;
    f->still_g_m2[i] += d * (g[i] - f->still_g_mean[i]);
  }

  for(int i = 0; i < 3; i++) {
    float d = a[i] - f->still_a_mean[i];
    f->still_a_mean[i] += d * inv;
    f->still_a_m2[i] += d * (a[i] - f->still_a_mean[i]);
  }

  if(f->still_n < STILL_N) {
    return;
  }

  float vn = 1.0f / (float)(f->still_n - 1u);
  float am = sqrtf(f->still_a_mean[0] * f->still_a_mean[0]
                  + f->still_a_mean[1] * f->still_a_mean[1]
                  + f->still_a_mean[2] * f->still_a_mean[2]);
  int quiet = 1;
  int plausible = fabsf(am - 1.0f) < STILL_ACC_ERR;

  for(int i = 0; i < 3; i++) {
    quiet = quiet && f->still_g_m2[i] * vn < STILL_GYRO_VAR && f->still_a_m2[i] * vn < STILL_ACC_VAR;
    plausible = plausible && fabsf(f->still_g_mean[i]) < GYRO_BIAS_MAX;
  }

  if(quiet && f->acal_active) {
    accel_cal_offer(f, f->still_a_mean);
  }

  if(quiet && plausible) {
    for(int i = 0; i < 3; i++) {
      f->gyro_bias[i] = f->gyro_cal ? 0.5f * (f->gyro_bias[i] + f->still_g_mean[i]) : f->still_g_mean[i];
    }
    f->gyro_cal = 1u;
  }

  still_reset(f);
}

static int solve(float a[9][10], int n, float x[9]) {
  float big = 0.0f;

  for(int r = 0; r < n; r++) {
    big = fmaxf(big, fabsf(a[r][r]));
  }

  for(int col = 0; col < n; col++) {
    int piv = col;
    for(int r = col + 1; r < n; r++) {
      if(fabsf(a[r][col]) > fabsf(a[piv][col])) {
        piv = r;
      }
    }
    if(!(fabsf(a[piv][col]) > SOLVE_PIVOT_REL * big)) {
      return -1;
    }
    for(int c = 0; c <= n; c++) {
      float t = a[col][c];
      a[col][c] = a[piv][c];
      a[piv][c] = t;
    }
    for(int r = col + 1; r < n; r++) {
      float k = a[r][col] / a[col][col];
      for(int c = col; c <= n; c++) {
        a[r][c] -= k * a[col][c];
      }
    }
  }

  for(int r = n -1; r >= 0; r--) {
    float acc = a[r][n];
    for(int c = r + 1; c < n; c++) {
      acc -= a[r][c] * x[c];
    }
    x[r] = acc / a[r][r];
  }

  return 0;
}

static void jacobi3(float s[3][3], float v[3][3]) {
  for(int i = 0; i < 3; i++) {
    for(int j = 0; j < 3; j++) {
      v[i][j] = (i == j) ? 1.0f : 0.0f;
    }
  }

  for(int sweep = 0; sweep < JACOBI_SWEEPS; sweep++) {
    for(int p = 0; p < 2; p++) {
      for(int q = p + 1; q < 3; q++) {
        if(fabsf(s[p][q]) <= 1.0e-9f * (fabsf(s[p][p]) + fabsf(s[q][q]))) {
          s[p][q] = 0.0f;
          s[q][p] = 0.0f;
          continue;
        }
        float th = (s[q][q] - s[p][p]) / (2.0f * s[p][q]);
        float t = (th >= 0.0f ? 1.0f : -1.0f) / (fabsf(th) + sqrtf(th * th + 1.0f));
        float c = 1.0f / sqrtf(t * t + 1.0f);
        float sn = t*c;
        // We need S = J.S.J^T
        // This is S = S.J^T
        for(int k = 0; k < 3; k++) {
          float skp = s[k][p];
          float skq = s[k][q];
          s[k][p] = c * skp - sn * skq;
          s[k][q] = sn * skp + c * skq;
        }
        // This is S = J.S
        for(int k = 0; k < 3; k++) {
          float spk = s[p][k];
          float sqk = s[q][k];
          s[p][k] = c * spk - sn * sqk;
          s[q][k] = sn * spk + c * sqk;
        }
        // This is V = V.J^T
        // The above gives us Eigen Values
        // and this gives up Eigen vectors
        for(int k = 0; k < 3; k++) {
          float vkp = v[k][p];
          float vkq = v[k][q];
          v[k][p] = c * vkp - sn * vkq;
          v[k][q] = sn * vkp + c * vkq;
        }
      }
    }
  }
}

static void mag_mean(const struct fusion* f, float mean[3]) {
  for(int i = 0; i < 3; i++) {
    mean[i] = 0.0f;
  }

  for(uint32_t k = 0; k < f->mag_count; k++) {
    for(int i = 0; i < 3; i++) {
      mean[i] += f->mag_buf[k][i];
    }
  }

  for(int i = 0; i < 3; i++) {
    mean[i] /= (float)f->mag_count;
  }
}

static int mag_accept(struct fusion* f, const float mean[3], const float x0[3], float w[3][3], float rad) {
  uint32_t n = f->mag_count;
  if(!(rad >= MAG_R_MIN && rad <= MAG_R_MAX)) {
    return 0;
  }

  float lo[3] = { 1.0e9f, 1.0e9f, 1.0e9f }, hi[3] = { -1.0e9f, -1.0e9f, -1.0e9f };
  float sse = 0.0f;
  for(uint32_t k = 0; k < n; k++) {
    float d[3], cc[3];
    for(int i = 0; i < 3; i++) {
      d[i] = f->mag_buf[k][i] - mean[i] - x0[i];
    }
    for(int i = 0; i < 3; i++) {
      cc[i] = w[i][0] * d[0] + w[i][1] * d[1] + w[i][2] * d[2];
      lo[i] = fminf(lo[i], cc[i]);
      hi[i] = fmaxf(hi[i], cc[i]);
    }
    float e = sqrtf(cc[0] * cc[0] + cc[1] * cc[1] + cc[2] * cc[2]) - rad;
    sse += e * e;
  }
  for(int i = 0; i < 3; i++) {
    if(hi[i] - lo[i] < rad) {
      return 0;
    }
  }
  if(sqrtf(sse / (float)n) > MAG_FIT_RMS * rad) {
    return 0;
  }
  for(int i = 0; i < 3; i++) {
    f->mag_offset[i] = (mean[i] + x0[i]) / MAG_SCALE;
    for(int j = 0; j < 3; j++) {
      f->mag_matrix[i][j] = w[i][j];
    }
  }
  f->mag_radius = rad / MAG_SCALE;
  f->mag_cal = 1u;
  return 1;
}

static void mag_fit_sphere(struct fusion* f) {
  float mean[3];
  mag_mean(f, mean);
  float a[9][10];
  for(int r = 0; r < 4; r++) {
    for(int c = 0; c < 5; c++){
      a[r][c] = 0.0f;
    }
  }
  for(uint32_t k = 0; k < f->mag_count; k++) {
    float x = f->mag_buf[k][0] - mean[0];
    float y = f->mag_buf[k][1] - mean[1];
    float z = f->mag_buf[k][2] - mean[2];
    float p[5] = { x, y, z, 1.0f, x * x + y * y + z * z };
    for(int r = 0; r < 4; r++) {
      for(int c = 0; c < 5; c++) {
        a[r][c] += p[r] * p[c];
      }
    }
  }
  float th[9];
  if(solve(a, 4, th)) {
    return;
  }
  float x0[3] = { 0.5f * th[0], 0.5f * th[1], 0.5f * th[2] };
  float r2 = th[3] + x0[0] * x0[0] + x0[1] * x0[1] + x0[2] * x0[2];
  if(r2 <= 0.0f) {
    return;
  }
  float w[3][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
  mag_accept(f, mean, x0, w, sqrtf(r2));
}

static int mag_fit_ellipsoid(struct fusion* f) {
  float mean[3];
  mag_mean(f, mean);
  float a[9][10];

  for(int r = 0; r < 9; r++) {
    for(int c = 0; c < 10; c++) {
      a[r][c] = 0.0f;
    }
  }

  for(uint32_t k = 0; k < f->mag_count; k++) {
    float x = f->mag_buf[k][0] - mean[0];
    float y = f->mag_buf[k][1] - mean[1];
    float z = f->mag_buf[k][2] - mean[2];
    float p[10] = { x * x, y * y, z * z,
                    2.0f * x * y, 2.0f * x * z, 2.0f * y * z,
                    2.0f * x, 2.0f * y, 2.0f * z,
                    1.0f };
    for(int r = 0; r < 9; r++) {
      for(int c = 0; c < 10; c++) {
        a[r][c] += p[r] * p[c];
      }
    }
  }

  float th[9];
  if(solve(a, 9, th)) {
    return 0;
  }

  float quad[3][3] = { { th[0], th[3], th[4] },
                       { th[3], th[1], th[5] },
                       {th[4], th[5], th[2] }
  };
  float ev[3][3];
  jacobi3(quad, ev);

  float mu[3] = { quad[0][0], quad[1][1], quad[2][2] };
  if(!(mu[0] > 0.0f && mu[1] > 0.0f && mu[2] > 0.0f)) {
    return 0;
  }

  float vt[3], x0[3];
  for(int i = 0; i < 3; i++) {
    vt[i] = -(ev[0][i] * th[6] + ev[1][i] * th[7] + ev[2][i] * th[8]) / mu[i];
  }

  float kq = 1.0f;
  for(int i = 0; i < 3; i++) {
    x0[i] = ev[i][0] * vt[0] + ev[i][1] * vt[1] + ev[i][2] * vt[2];
    kq += mu[i] * vt[i] * vt[i];
  }

  float lam[3] = { mu[0] / kq, mu[1] / kq, mu[2] / kq };
  float rad = 1.0f / sqrtf(cbrtf(lam[0] * lam[1] * lam[2]));
  float lmin = fminf(lam[0], fminf(lam[1], lam[2]));
  float lmax = fmaxf(lam[0], fmaxf(lam[1], lam[2]));
  // If lmax/lmin > 1,5^2 lmax/lmin are semi-axes ( Example lmax = 1/a^2 => b^2/a^2 > 1.5^2 => too skewed)
  if(lmax > MAG_ELL_SHAPE * MAG_ELL_SHAPE * lmin) {
    return 0;
  }

  float w[3][3];
  for(int i = 0; i < 3; i++) {
    for(int j = 0; j < 3; j++) {
      w[i][j] = 0.0f;
      for(int k = 0; k < 3; k++) {
        w[i][j] += ev[i][k] * rad * sqrtf(lam[k]) * ev[j][k];
      }
    }
  }

  return mag_accept(f, mean, x0, w, rad);
}

static void mag_add(struct fusion* f, const float m[3]) {
  if(f->mag_count > 0u) {
    float d0 = m[0] - f->mag_last[0], d1 = m[1] - f->mag_last[1], d2 = m[2] - f->mag_last[2];
    if(d0 * d0 + d1 * d1 + d2 * d2 < MAG_GATE * MAG_GATE) {
      return;
    }
  }

  for(int i = 0; i < 3; i++) {
    f->mag_buf[f->mag_head][i] = m[i];
    f->mag_last[i] = m[i];
  }

  f->mag_head = (f->mag_head + 1u) & (FUSION_MAG_BUF - 1u);
  if(f->mag_count < FUSION_MAG_BUF) {
    f->mag_count++;
  }

  f->mag_since_fit++;
  if(f->mag_count >= MAG_MIN_FIT && f->mag_since_fit >= MAG_FIT_EVERY) {
    f->mag_since_fit = 0u;
    if(f->mag_count >= MAG_ELL_MIN && mag_fit_ellipsoid(f)) {
      f->mag_ellipsoid = 1u;
    } else if(!f->mag_ellipsoid) {
      mag_fit_sphere(f);
    }
  }
}

static void q_mul(float r[4], const float a[4], const float b[4]) {
  float w = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
  float x = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
  float y = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1];
  float z = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0];
  r[0] = w;
  r[1] = x;
  r[2] = y;
  r[3] = z;
}

static void q_conj(float r[4], const float q[4]) {
  r[0] = q[0];
  r[1] = -q[1];
  r[2] = -q[2];
  r[3] = -q[3];
}

static void q_normalize(float q[4]) {
  float inv = 1.0f / sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  q[0] *= inv;
  q[1] *= inv;
  q[2] *= inv;
  q[3] *= inv;
}

static void q_rotate_vec(float out[3], const float q[4], const float v[3]) {
  float p[4] = {0.0f, v[0], v[1], v[2] };
  float qc[4];
  q_conj(qc, q);
  q_mul(p, q, p);
  q_mul(p, p, qc);
  out[0] = p[1];
  out[1] = p[2];
  out[2] = p[3];
}

static void q_integrate(float q[4], const float w[3], float dt) {
  float wn = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
  if(wn < 1.0e-9f) {
    return;
  }

  float half = 0.5f * wn * dt;
  float k = sinf(half) / wn;
  float d[4] = { cosf(half), w[0] * k, w[1] * k, w[2] * k };

  q_mul(q, q, d);
  q_normalize(q);
}

static void q_from_to(float q[4], const float u[3], const float t[3]) {
  q[0] = 1.0f + u[0] * t[0] + u[1] * t[1] + u[2] * t[2];
  q[1] = u[1] * t[2] - u[2] * t[1];
  q[2] = u[2] * t[0] - u[0] * t[2];
  q[3] = u[0] * t[1] - u[1] * t[0];

  if(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3] < 1.0e-12f) {
    q[0] = 0.0f;
    q[1] = 0.0f;
    q[2] = u[2];
    q[3] = -u[1];
    if(q[2] * q[2] + q[3] * q[3] < 0.01f) {
      q[1] = -u[2];
      q[2] = 0.0f;
      q[3] = u[0];
    }
  }
  q_normalize(q);
}

int fusion_set_accel_cal(struct fusion* f, const float offset[3], const float scale[3]) {
  for(int i = 0; i < 3; i++) {
    if(!(fabsf(offset[i]) <= ACAL_OFFSET_MAX) || !(fabsf(scale[i] - 1.0f) <= ACAL_SCALE_ERR)) {
      return -2;
    }
  }

  for(int i = 0; i < 3; i++) {
    f->acc_offset[i] = offset[i];
    f->acc_gain[i] = 1.0f / scale[i];
  }
  return 0;
}

void fusion_accel_cal_start(struct fusion* f) {
  for(int i = 0; i < 3; i++) {
    f->acc_offset[i] = 0.0f;
    f->acc_gain[i] = 1.0f;
  }

  for(int i = 0; i < 6; i++) {
    f->acal_best[i] = 0.0f;
  }

  f->acal_have = 0u;
  f->acal_active = 1u;
  still_reset(f);
}

int fusion_accel_cal_finish(struct fusion* f, float offset[3], float scale[3]) {
  if(!f->acal_active || f->acal_have != 0x3Fu) {
    return -1;
  }

  for(int j = 0; j < 3; j++) {
    float up = f->acal_pose[2 * j][j];
    float down = f->acal_pose[2 * j + 1][j];
    offset[j] = 0.5f * (up + down);
    scale[j] = 0.5f * (up - down);
  }

  for(int k = 0; k < 6; k++) {
    int j = k /2;
    float c[3];
    for(int i = 0; i < 3; i++) {
      c[i] = (f->acal_pose[k][i] - offset[i]) / scale[i];
    }
    float cn = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    if(fabsf(c[j]) < ACAL_TILT * cn) {
      f->acal_have &= (uint8_t)~(1u << k);
      f->acal_best[k] = 0.0f;
    }
  }

  if(f->acal_have != 0x3Fu) {
    return -1;
  }
  int rc = fusion_set_accel_cal(f, offset, scale);
  if(rc == 0) {
    f->acal_active = 0u;
  }

  return rc;
}

void fusion_update(struct fusion* f, const struct imu_sample* s, float dt) {
  float a[3] = {
    ((float)s->ax / IMU_ACCEL_LSB_PER_G - f->acc_offset[0]) * f->acc_gain[0],
    ((float)s->ay / IMU_ACCEL_LSB_PER_G - f->acc_offset[1]) * f->acc_gain[1],
    ((float)s->az / IMU_ACCEL_LSB_PER_G - f->acc_offset[2]) * f->acc_gain[2],
  };
  float g[3] = {
    (float)s->gx / IMU_GYRO_LSB_PER_DPS,
    (float)s->gy / IMU_GYRO_LSB_PER_DPS,
    (float)s->gz / IMU_GYRO_LSB_PER_DPS,
  };
  float amag = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);

  still_update(f, g, a);
  int mag_valid = s->mag_ok && !s->mag_ovf;
  float m[3] = { 0.0f, 0.0f, 0.0f };
  if(mag_valid) {
    m[0] = (float)s->mx * IMU_MAG_UT_PER_LSB;
    m[1] = -(float)s->my * IMU_MAG_UT_PER_LSB;
    m[2] = -(float)s->mz * IMU_MAG_UT_PER_LSB;

    float mn[3] = {m[0] * MAG_SCALE, m[1] * MAG_SCALE, m[2] * MAG_SCALE };
    mag_add(f, mn);
  }

  if(!f->aligned) {
    if(amag > 0.5f) {
      float ah[3] = { a[0] / amag, a[1] / amag, a[2] / amag };
      q_from_to(f->q, ah, WORLD_UP);
      f->aligned = 1u;
    }
    return;
  }

  float w[3] = {
    (g[0] - f->gyro_bias[0]) * DEG2RAD,
    (g[1] - f->gyro_bias[1]) * DEG2RAD,
    (g[2] - f->gyro_bias[2]) * DEG2RAD,
  };
  q_integrate(f->q, w, dt);

  float qc[4], v[3];
  q_conj(qc, f->q);
  q_rotate_vec(v, qc, WORLD_UP);

  float e[3] = { 0.0f, 0.0f, 0.0f };
  float wa = 1.0f - fabsf(amag - 1.0f) / ACC_REJECT;
  if(wa > 0.0f) {
    float ah[3] = { a[0] / amag, a[1] / amag, a[2] / amag }, qa[4];
    q_from_to(qa, ah, v);

    float k = 2.0f * KP_ACC * wa;
    e[0] = k * qa[1];
    e[1] = k * qa[2];
    e[2] = k * qa[3];
  }

  if(mag_valid && f->mode == FUSION_9AXIS && f->mag_cal) {
    float d[3] = { m[0] - f->mag_offset[0], m[1] - f->mag_offset[1], m[2] - f->mag_offset[2],};
    float c[3];
    for(int i = 0; i < 3; i++) {
      c[i] = f->mag_matrix[i][0] * d[0] + f->mag_matrix[i][1] * d[1] + f->mag_matrix[i][2] * d[2];
    }

    float cmag = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    float wm = 1.0f - fabsf(cmag - f->mag_radius) / (MAG_REJECT * f->mag_radius);
    if(wm > 0.0f) {
      float h[3];
      q_rotate_vec(h, f->q, c);

      float hn = sqrtf(h[0] * h[0] + h[1] * h[1]);
      if(hn > 0.0f) {
        float hh[3] = { h[0] / hn, h[1] / hn, 0.0f };
        float qm[4];
        q_from_to(qm, hh, WORLD_NORTH);
        if(!f->yaw_aligned) {
          q_mul(f->q, qm, f->q);
          q_normalize(f->q);
          f->yaw_aligned = 1u;
        } else if(fabsf(qm[3]) <= MAG_HEAD_GATE || f->mag_reject_s >= MAG_RECOVER_S) {
          if(fabsf(qm[3]) <= MAG_HEAD_AGREE) {
            f->mag_reject_s = 0.0f;
          }
          float k = 2.0f * KP_MAG * wm * qm[3];
          e[0] += k * v[0];
          e[1] += k * v[1];
          e[2] += k * v[2];
        } else {
          f->mag_reject_s += dt;
        }
      }
    }
  }
  q_integrate(f->q, e, dt);
}

/* Just for printing values to the console */
void fusion_euler(const struct fusion *f, float *roll, float *pitch, float *yaw) {
  float w = f->q[0];
  float x = f->q[1];
  float y = f->q[2];
  float z = f->q[3];
  float sp = 2.0f * (w * y - z * x);

  sp = fmaxf(-1.0f, fminf(1.0f, sp));
  *pitch = asinf(sp) * RAD2DEG;
  if(sp < -EULER_GIMBAL_SIN) {
    *roll = 0.0f;
    *yaw = 2.0f * atan2f(x, w) * RAD2DEG;
  } else if(sp > EULER_GIMBAL_SIN) {
    *roll = 0.0f;
    *yaw = -2.0f * atan2f(x, w) * RAD2DEG;
  } else {
    *roll = atan2f(2.0f * (w * x + y * z), 1.0f - 2.0f * (x * x + y * y)) * RAD2DEG;
    *yaw = atan2f(2.0f * (w * z + x * y), 1.0f - 2.0f * (y * y + z * z)) * RAD2DEG;
  }

  if(*yaw > 180.0f) {
    *yaw -= 360.0f;
  } else if(*yaw <= -180.0f) {
    *yaw += 360.0f;
  }
}
