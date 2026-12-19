#!/bin/bash
UEFI_FD="./Build/J500MPkg-${_TARGET_ARCH_TYPE}/${_TARGET_BUILD_MODE}_${TOOL_CHAIN_TAG}/FV/J500M_UEFI.fd"
BOOTSHIM="./BootShim/${_TARGET_ARCH_TYPE}/BootShim.bin"
PAYLOAD="./Build/J500MPkg-${_TARGET_ARCH_TYPE}/${_TARGET_BUILD_MODE}_${TOOL_CHAIN_TAG}/FV/J500M_UEFI.fd-bootshim"
QCDT="./ImageResources/DTBs/J500M.qcdt"
PACKAGER="./ImageResources/make_j500m_bootimg.py"
OUTPUT_IMG="Mu-J500M.img"

[ -f "${UEFI_FD}" ] || { echo "ERROR: ${UEFI_FD} not found"; exit 1; }
[ -f "${BOOTSHIM}" ] || { echo "ERROR: ${BOOTSHIM} not found"; exit 1; }

cat "${BOOTSHIM}" "${UEFI_FD}" > "${PAYLOAD}" || exit 1
python3 "${PACKAGER}" "${PAYLOAD}" "${QCDT}" "${OUTPUT_IMG}" || exit 1
sha256sum "${OUTPUT_IMG}" > "${OUTPUT_IMG}.sha256"
echo "Saved build artifact to ${OUTPUT_IMG}"