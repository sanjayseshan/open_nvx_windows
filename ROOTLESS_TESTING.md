# Rootless VFIO testing

Use this once per Linux host to let a regular login launch the QEMU VFIO test
runners without `sudo`:

```sh
sudo tools/setup_rootless_vfio.sh "$USER"
```

The setup adds the selected login to the `kvm` group, configures udev access to
`/dev/kvm` and VFIO device nodes, and sets the group's memlock limit to
unlimited. Log out and back in so the new group and PAM limit are applied.
Then verify the session before launching a VM:

```sh
id
ulimit -Sl
test -r /dev/kvm -a -w /dev/kvm
test -r /dev/vfio/vfio -a -w /dev/vfio/vfio
```

`ulimit -Sl` should report `unlimited`. The VFIO GPU and its audio function
must already be bound to `vfio-pci`; this script does not change PCI driver
binding or host GPU ownership. Select a device with `NVX_GPU_BDF` and
`NVX_GPU_AUDIO_BDF` when launching a runner if it is not the default.

Membership in `kvm` grants access to `/dev/kvm` and every VFIO group on the
host. Use a dedicated test account if that access scope is too broad. The
script is idempotent; run it again after adding another test user.

## VNC on the 1660 diagnostic VM

The runner forwards host TCP port 5911 to TightVNC inside XP on port 5900.
Connect to `127.0.0.1` using the viewer's **port** option (some viewers write
this as `127.0.0.1::5911`; a single colon may mean a VNC display number).
The guest setup configures TightVNC to accept connections without a password.
If the viewer still prompts for authentication, rerun `vm/vnc/setup_vnc.bat`
inside the guest and restart the TightVNC service; the setup explicitly
disables VNC and control authentication. Keep the host forwarding bound to
loopback when using no VNC password.
