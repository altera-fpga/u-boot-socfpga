// SPDX-License-Identifier: GPL-2.0+
/*
 * Copyright (C) 2020 Intel Corporation <www.intel.com>
 * Copyright (C) 2025 Altera Corporation <www.altera.com>
 *
 */

#include <cpu_func.h>
#include <asm/arch/mailbox_s10.h>
#include <asm/ptrace.h>
#include <asm/system.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/intel-smc.h>
#include <linux/string.h>

#define SMC_CERT_POLL_RETRIES		20

int invoke_smc(u32 func_id, u64 *args, int arg_len, u64 *ret_arg, int ret_len)
{
	struct pt_regs regs;

	memset(&regs, 0, sizeof(regs));
	regs.regs[0] = func_id;

	if (args)
		memcpy(&regs.regs[1], args, arg_len * sizeof(*args));

	smc_call(&regs);

	if (ret_arg)
		memcpy(ret_arg, &regs.regs[1], ret_len * sizeof(*ret_arg));

	return regs.regs[0];
}

int smc_send_mailbox(u32 cmd, u32 len, u32 *arg, u8 urgent, u32 *resp_buf_len,
		     u32 *resp_buf)
{
	int ret;
	u64 args[6];
	u64 resp[3];

	args[0] = cmd;
	args[1] = (u64)arg;
	args[2] = len;
	args[3] = urgent;
	args[4] = (u64)resp_buf;

	if (arg && len > 0)
		flush_dcache_range((uintptr_t)arg, (uintptr_t)(arg + len));

	if (resp_buf && resp_buf_len && *resp_buf_len > 0) {
		args[5] = *resp_buf_len;
		flush_dcache_range((uintptr_t)resp_buf, (uintptr_t)(resp_buf + *resp_buf_len));
	} else {
		args[5] = 0;
	}

	ret = invoke_smc(INTEL_SIP_SMC_MBOX_SEND_CMD, args, ARRAY_SIZE(args),
			 resp, ARRAY_SIZE(resp));

	if (ret == INTEL_SIP_SMC_STATUS_OK && resp_buf && resp_buf_len) {
		invalidate_dcache_range((uintptr_t)resp_buf, (uintptr_t)(resp_buf + *resp_buf_len));
		if (!resp[0])
			*resp_buf_len = resp[1];
	}

	return (int)resp[0];
}

static int smc_certificate_status(int smc_status, u64 mbox_error,
				  u64 proc_status, u32 *resp_buf_len,
				  u32 *resp_buf)
{
	if (resp_buf && resp_buf_len && *resp_buf_len) {
		resp_buf[0] = (u32)proc_status;
		*resp_buf_len = 1;
	}

	if (smc_status == INTEL_SIP_SMC_STATUS_OK) {
		if (mbox_error)
			return (int)mbox_error;
		return 0;
	}

	if (smc_status == INTEL_SIP_SMC_RETURN_UNKNOWN_FUNCTION)
		return MBOX_RESP_UNKNOWN;

	if (smc_status == INTEL_SIP_SMC_STATUS_BUSY)
		return MBOX_RESP_DEVICE_BUSY;

	if (smc_status == INTEL_SIP_SMC_STATUS_ERROR && mbox_error)
		return (int)mbox_error;

	return -EIO;
}

int smc_send_certificate(u32 *cert, u32 len_bytes, u32 *resp_buf_len,
			 u32 *resp_buf)
{
	int ret, i;
	u64 args[3];
	u64 smc_ret[2];

	if (!cert || !len_bytes || (len_bytes & 0x3))
		return -EINVAL;

	args[0] = (MBOX_CLIENT_ID_UBOOT << 4) | MBOX_ID_UBOOT;
	args[1] = (uintptr_t)cert;
	args[2] = len_bytes;

	flush_dcache_range((uintptr_t)cert, (uintptr_t)cert + len_bytes);

	ret = invoke_smc(INTEL_SIP_SMC_ASYNC_FCS_SEND_CERTIFICATE, args,
			 ARRAY_SIZE(args), smc_ret, ARRAY_SIZE(smc_ret));

	/*
	 * ATF selects CERTIFICATE or CERTIFICATE_EX. When the header plus
	 * payload would exceed MBOX_CMD_MAX_WORD (1024 words), ATF sends
	 * CERTIFICATE_EX and finishes inside this call. A smaller payload is
	 * only queued, so poll that transaction for the SDM result.
	 */
	if (len_bytes / sizeof(u32) + 1 > MBOX_CMD_MAX_WORD ||
	    ret != INTEL_SIP_SMC_STATUS_OK)
		return smc_certificate_status(ret, smc_ret[0], smc_ret[1],
					      resp_buf_len, resp_buf);

	for (i = 0; i < SMC_CERT_POLL_RETRIES; i++) {
		u64 poll_ret[2] = {0};

		ret = invoke_smc(INTEL_SIP_SMC_ASYNC_RESP_POLL, args, 1,
				 poll_ret, ARRAY_SIZE(poll_ret));
		if (ret == INTEL_SIP_SMC_STATUS_NO_RESPONSE) {
			mdelay(50);
			continue;
		}

		if (ret != INTEL_SIP_SMC_STATUS_OK)
			memset(poll_ret, 0, sizeof(poll_ret));

		return smc_certificate_status(ret, poll_ret[0], poll_ret[1],
					      resp_buf_len, resp_buf);
	}

	return -ETIMEDOUT;
}

int smc_get_usercode(u32 *usercode)
{
	int ret;
	u64 resp;

	if (!usercode)
		return -EINVAL;

	ret = invoke_smc(INTEL_SIP_SMC_GET_USERCODE, NULL, 0,
			 &resp, 1);

	if (ret == INTEL_SIP_SMC_STATUS_OK)
		*usercode = (u32)resp;

	return ret;
}
