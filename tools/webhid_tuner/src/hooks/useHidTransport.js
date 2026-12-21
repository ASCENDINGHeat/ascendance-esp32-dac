import { useCallback, useEffect, useRef, useState } from 'react';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  SUB_EXT_STATE,
  SUB_MIXER,
  encodeGetBand,
} from '../hid/protocol.js';

export function useHidTransport({
  hidDeviceRef,
  appendLog,
  recordHidTraceRef,
  onInputReportRef,
  onConnectedRef,
  onDisconnectedRef,
}) {
  const [connected, setConnected] = useState(false);
  const sendQueueRef = useRef(Promise.resolve(false));

  const sendReport = useCallback(
    (bytes) => {
      const dev = hidDeviceRef.current;
      if (!dev || !dev.opened) return Promise.resolve(false);
      const next = sendQueueRef.current.then(async () => {
        const activeDev = hidDeviceRef.current;
        if (!activeDev || !activeDev.opened) return false;
        try {
          await activeDev.sendReport(0x00, bytes);
          recordHidTraceRef.current?.('TX', bytes);
          return true;
        } catch (e) {
          appendLog(`HID send error: ${e.message}`);
          return false;
        }
      });
      sendQueueRef.current = next.catch(() => false);
      return next;
    },
    [appendLog, hidDeviceRef, recordHidTraceRef]
  );

  const fetchAllSlotState = useCallback(async () => {
    for (let b = 0; b < 10; b++) await sendReport(encodeGetBand(b, CH_LEFT));
    for (let b = 0; b < 10; b++) await sendReport(encodeGetBand(b, CH_RIGHT));
    await sendReport(encodeGetBand(SUB_MIXER, CH_LINKED));
    await sendReport(encodeGetBand(SUB_EXT_STATE, CH_LINKED));
  }, [sendReport]);

  const attachDevice = useCallback(
    async (device, reason = 'manual') => {
      if (!device || hidDeviceRef.current === device) return false;
      try {
        if (!device.opened) {
          await device.open();
        }
        device.oninputreport = (evt) => onInputReportRef.current?.(evt);
        hidDeviceRef.current = device;
        sendQueueRef.current = Promise.resolve(true);
        setConnected(true);
        appendLog(
          reason === 'auto'
            ? `Auto-reconnected to ${device.productName || 'ASCENDANCE Hi-Fi DAC'}`
            : `Connected to ${device.productName || 'ASCENDANCE Hi-Fi DAC'}`
        );
        await fetchAllSlotState();
        await onConnectedRef.current?.();
        return true;
      } catch (err) {
        if (reason !== 'auto') {
          appendLog(`Connection error: ${err.message}`);
        }
        return false;
      }
    },
    [appendLog, fetchAllSlotState, hidDeviceRef, onConnectedRef, onInputReportRef]
  );

  useEffect(() => {
    if (typeof navigator === 'undefined' || !navigator.hid) return undefined;

    let cancelled = false;
    navigator.hid
      .getDevices()
      .then((paired) => {
        if (cancelled || hidDeviceRef.current) return;
        const dev = paired.find((d) => d.vendorId === 0x303a && d.productId === 0x4002);
        if (dev) attachDevice(dev, 'auto');
      })
      .catch(() => {});

    const onConnect = (evt) => {
      const dev = evt.device;
      if (!hidDeviceRef.current && dev?.vendorId === 0x303a && dev?.productId === 0x4002) {
        attachDevice(dev, 'auto');
      }
    };

    const onDisconnect = (evt) => {
      const cur = hidDeviceRef.current;
      if (
        (cur && evt.device === cur) ||
        (evt.device?.vendorId === 0x303a && evt.device?.productId === 0x4002 && cur)
      ) {
        cur.oninputreport = null;
        hidDeviceRef.current = null;
        sendQueueRef.current = Promise.resolve(false);
        setConnected(false);
        onDisconnectedRef.current?.();
        appendLog('USB DAC disconnected.');
      }
    };

    navigator.hid.addEventListener('connect', onConnect);
    navigator.hid.addEventListener('disconnect', onDisconnect);
    return () => {
      cancelled = true;
      navigator.hid.removeEventListener('connect', onConnect);
      navigator.hid.removeEventListener('disconnect', onDisconnect);
    };
  }, [appendLog, attachDevice, hidDeviceRef, onDisconnectedRef]);

  const handleConnectToggle = useCallback(async () => {
    const curDev = hidDeviceRef.current;
    if (curDev) {
      curDev.oninputreport = null;
      try {
        if (curDev.opened) {
          await curDev.close();
        }
      } catch (err) {
        appendLog(`Close notice: ${err.message}`);
      } finally {
        hidDeviceRef.current = null;
        sendQueueRef.current = Promise.resolve(false);
        setConnected(false);
        onDisconnectedRef.current?.();
        appendLog('Disconnected from device.');
      }
      return;
    }
    if (!navigator.hid) {
      alert('WebHID is not supported in this browser. Please use Google Chrome or Microsoft Edge.');
      return;
    }
    try {
      const paired = await navigator.hid.getDevices();
      let device = paired.find((d) => d.vendorId === 0x303a && d.productId === 0x4002);
      if (!device) {
        const devices = await navigator.hid.requestDevice({
          filters: [{ vendorId: 0x303a, productId: 0x4002 }],
        });
        if (devices.length === 0) return;
        device = devices[0];
      }
      await attachDevice(device, 'manual');
    } catch (err) {
      appendLog(`Connection error: ${err.message}`);
    }
  }, [appendLog, attachDevice, hidDeviceRef, onDisconnectedRef]);

  return {
    connected,
    sendReport,
    fetchAllSlotState,
    handleConnectToggle,
  };
}
