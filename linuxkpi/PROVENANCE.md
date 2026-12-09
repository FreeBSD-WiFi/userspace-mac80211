# linuxkpi — provenance

| Item | Value |
|---|---|
| Upstream | `../project_rea_wcam/freewificam` (`components/linuxkpi/`), pin `fdceccb95dc85c70229709973ffcd150e643c7cd` |
| License | BSD-3-Clause (first-party clean-room Linux API face of the prior line) |
| Import | 169 files, baseline bytes copied by `tools/import-linuxkpi.sh` |
| OS backend | the board's CMSIS-RTOS2 facade (`os/cmsis2/cmsis2.h`) |
| Consumer | mac80211/cfg80211/rtw88 on FreeRTOS (this repo), not net80211 |

The baseline is the prior line's RTOS linuxkpi: the service core (workqueue,
timers, RCU, locks, completion, tasklets, memory), the net-device face, the
skb pool, the firmware registry and the Linux USB URB engine. It was imported
verbatim except for the divergences in `DIVERGENCES.md`.

## Files

| File | sha256 |
|---|---|
| `linuxkpi/fw_registry.c` | `2748b259f1324aea7f9971426d39bfcae3215f0560563f685cf0445c7e2d7850` |
| `linuxkpi/fw_registry.h` | `82b826ae86f996841d29ff95e69b45e653f6ff632b54c1e1b1f4d3dc84f3ac6d` |
| `linuxkpi/linuxkpi_compat.c` | `8a6dddbed00bc8f5731c563b52858c9da35e586dc257afbdd29008dd74e26125` |
| `linuxkpi/linuxkpi_core.c` | `ae08ae15da1b5a8dc34c77607f1362dddae54fb095333aeb9253b77de724e8c4` |
| `linuxkpi/linuxkpi_core.h` | `37a7e485ba2a6e6549e3954f781cfdc42dafc9894988eb01b83755627bace51d` |
| `linuxkpi/linuxkpi_impl.h` | `5fd075e0e3c3518cb7adea32455abd483da9a240b6e75a46f96b3686fba28403` |
| `linuxkpi/linuxkpi_netdev.c` | `63cd595d251c8df023f4e278d638780a15e2546f7b3c5dc88cb3057726a557ff` |
| `linuxkpi/linuxkpi_osdep.c` | `be7ad7b97d0c015a909931a9139b3b756179c8f5a2c51e719ff6dbd882332aaa` |
| `linuxkpi/linuxkpi_platform_target.c` | `cc2052f2f5c55ff6e08142b66da9faef38ced2b0188eaff01e83f3b644150cb2` |
| `linuxkpi/linuxkpi_txq_audit.h` | `913dbaaaa53540cee8f5e0d82df3a05fce6dbdbac56f80287b9afc28358950aa` |
| `linuxkpi/lkpi_census.h` | `6492bb72a656a1703fbf870264d0ce51b96ffd3d8b91fd62fd492b971fa714c0` |
| `linuxkpi/lkpi_rxtrace.h` | `feaefb2e762824c9d6ad0e49de2b094087a1cd195ac462b5a497c66ca436fb3d` |
| `linuxkpi/lkpi_tcp_trace.h` | `80c4881ca8f4c20349d71da226e39000991c3e100f2c633129cb48eb929a5566` |
| `linuxkpi/include/ulog.h` | `8b464a0ea1d8a484916bee75d9cf9fc6fb4de33a69f8375ff656d7afb5be55e9` |
| `linuxkpi/include/asm/atomic.h` | `be554b9d3cc25632ced8b8827a93a38dd42362aa869d6e1ec85a6861dec5099d` |
| `linuxkpi/include/asm/byteorder.h` | `a474177db088394ff0b18c1e4e6c7980ff1a410964106aa6a193b08af53de2c9` |
| `linuxkpi/include/asm/io.h` | `af62776bbad54f6717ccd40164eeca3b5ce0e2c3abcad4c9aed047aeb403a4b3` |
| `linuxkpi/include/asm/uaccess.h` | `b91281bffdac6a9f5e95af99516b600ca683cb1840569fbb1093e30ad8491114` |
| `linuxkpi/include/byteorder/big_endian.h` | `a1b831cd51d3324e0fcef4031fc794d9846bb4107ad8ca39e6fe42d3f2cbbd45` |
| `linuxkpi/include/byteorder/generic.h` | `06fd3d80318e729c9bff975e3964aec8ff560cf87b1f13620fadd4c023c3aac0` |
| `linuxkpi/include/byteorder/little_endian.h` | `cbd13aa19810dcae892f127c9f19de30db5e3b0beb2efe5a17f1bb3b9e9f9b30` |
| `linuxkpi/include/byteorder/swab.h` | `623d0ec0abeb63ca2734aa2f0402d2eff7d0cf99cb54ae06e92b29e66ebb06bb` |
| `linuxkpi/include/kunit/visibility.h` | `563fc44fc3d0f9fadd272b9cb29ce6de166438195db0e499b508d9e8a2017078` |
| `linuxkpi/include/linux/acpi.h` | `668d41e03d4be28178efe3afcd0b034b4c401a9c0da798e5ab284e368724aea7` |
| `linuxkpi/include/linux/atalk.h` | `b9c3dfe6ee3def9b679e924be05b48ebbebd2b9ee0bd9227a0748f091743bc77` |
| `linuxkpi/include/linux/atomic.h` | `d614d162e319983b98ea6c7c3c433861f4f0a446cf059e404d2a66bb0522c56e` |
| `linuxkpi/include/linux/average.h` | `ab5b6cd41388115a54ff66e295ea917b58534cfbb26bc45333f0da4135af79a5` |
| `linuxkpi/include/linux/bcd.h` | `0e9773c02c8f62a5014e3e6cef09e95314a9f6f2d1f8e98dd986d8779a5205c8` |
| `linuxkpi/include/linux/bitfield.h` | `93b48e4e251d1fa970f9ed089b217afec3dcda3c23864887ae7ef54a228e360d` |
| `linuxkpi/include/linux/bitops.h` | `3474cbd39b548b84734a53112bc8079086d0bb9ce9762b5f11c9fea776f59f7b` |
| `linuxkpi/include/linux/bits.h` | `c280f259127cd9d8dfe70b005692bdadef394f55d2fce7a073041de677cc7527` |
| `linuxkpi/include/linux/bsearch.h` | `eb1ae41a76c37501b559ef8b28b5161858a90a9c7b0d481e00276c0a667b245e` |
| `linuxkpi/include/linux/circ_buf.h` | `2514bbdbb6fc82c2a995b41c0de6f6d1152ec40412d4c7206aa807f4c82de4f8` |
| `linuxkpi/include/linux/cleanup.h` | `0faa308aa5083a09a00622389ef7c5eb917d5ecd285c8cfc956fe49ee85029c3` |
| `linuxkpi/include/linux/compiler.h` | `29533738f16ffb63baeaa412f9f5801ada0ba95aeada41fcc04b9d2694c9ca96` |
| `linuxkpi/include/linux/completion.h` | `7ae95a3c1c43e7b9e1f7e236bd8ec529d3c22adc3ed929c28d97c8f614ae2214` |
| `linuxkpi/include/linux/cpu.h` | `3a0db931251cb659edc069181408e080f4005abd3857c2a1494d122eb780ab45` |
| `linuxkpi/include/linux/crc32.h` | `aafce37f513ebb2bba1d9b0353b3d570b94b9d683780cbf32bd923e5b502f54e` |
| `linuxkpi/include/linux/ctype.h` | `43c208e745cbbab8000dd504c8f618b02fc854abfc3dc5ef5ea1b5fd58fbe6ce` |
| `linuxkpi/include/linux/debugfs.h` | `a1896150fa6d82d63c0d611588bbbea3a08dd78e05142b76f31058963db64a14` |
| `linuxkpi/include/linux/delay.h` | `b72e49433a800c3bb4af6f4fefba5cc4f2c20cee3ba384c3fb1a0ea7a5b2b547` |
| `linuxkpi/include/linux/devcoredump.h` | `53c89e4d58d643f9a78bd5ba8e49924194712fc5be1bbd8956d3e0791a2a4ae6` |
| `linuxkpi/include/linux/device.h` | `7d423c42d90ea51d04b54808a9abace905c09a27d13a165d605de83693d9a474` |
| `linuxkpi/include/linux/dma-mapping.h` | `5ab86ee373f614664ad934218ff58520bbafed39956ac93326c53500392fa370` |
| `linuxkpi/include/linux/dmapool.h` | `2ae9f402bec0890113658cacc0fe5b107105d29f620358dbf498fe130de2187e` |
| `linuxkpi/include/linux/dmi.h` | `93b691f7a76ba3fa8ce5accb5227aaf2432380012a4390abed46047aa5415c0d` |
| `linuxkpi/include/linux/err.h` | `3214cd992424608c42f05b1231aaed4030cbef02ca76d45ae452c10aa86bfd49` |
| `linuxkpi/include/linux/errno.h` | `e2a30296483cbcd98231ffa4dabd786897f27ad4e54dbc9afd09d1e3e9be21f4` |
| `linuxkpi/include/linux/etherdevice.h` | `349dc53c630f28acd1bdf56b53fe9d390bfd45eb8e716a65512ccc39e3efc929` |
| `linuxkpi/include/linux/ethtool.h` | `5196cc81b8405dad5821b5f04e16fd44eb801a5811fa465e7bd8f588e8ced72d` |
| `linuxkpi/include/linux/export.h` | `e6926074b0c27ed150bb93b84d703c8c5778f2d20cb8884b3e3c4ea79ac71fc4` |
| `linuxkpi/include/linux/fips.h` | `ecf9dfe35bb3251422280909608ada056e21f815e5793288b730a7ff4d373b60` |
| `linuxkpi/include/linux/firmware.h` | `8a402fbd4e9abca6a3172b61b7732379cb5fadee25e74d1eb8f0b21254245c87` |
| `linuxkpi/include/linux/fs.h` | `74c623da79f39d77344546ddbf0539cdd4be5ad7070358cf18cadc931d174ead` |
| `linuxkpi/include/linux/gfp.h` | `31c8f14d6708217ef75ed133528d8317f6332262f38e1a95ae1ca093e2ae3bcd` |
| `linuxkpi/include/linux/hex.h` | `260ef67018ea2ed5b8e38830d3add080d16053f6cb01f49b18d324920932cd4c` |
| `linuxkpi/include/linux/icmpv6.h` | `2dae7143fecad704fb2fa663cb60657babd21c26f1ab4f71a14d2eb21902af04` |
| `linuxkpi/include/linux/if.h` | `c7cf66f2e8193f0dac0864d2c220759e82fe01ffdca3eb1b8b4f3a9c986c6e80` |
| `linuxkpi/include/linux/if_arp.h` | `9aba4032c5bcfed2402d5fef87670608fbb9b10d167cf50dd3e4930f075efeb5` |
| `linuxkpi/include/linux/if_ether.h` | `c95bdc0ce591dae5d8b647c3359226b7565e502167625e9804fda3c5e0d8ad2d` |
| `linuxkpi/include/linux/if_packet.h` | `eafdde10a8ba0c8560b9e8e14c9f9acf2ff756283e38cd160f1ce377a1e42ca0` |
| `linuxkpi/include/linux/if_pppox.h` | `4505a1fddb11a7e339021cc29bd3e2cc0129c9d3f365b195c42f6d6c3d3c7935` |
| `linuxkpi/include/linux/in.h` | `c1eac15f01513a6af44715f13fa49bd812e76aa10af8a009d9bde46fd2d56603` |
| `linuxkpi/include/linux/in6.h` | `355458e21ec646e748d8aaf405dc3820ebc2c4df8c6bca5976d759b345cc17d9` |
| `linuxkpi/include/linux/inetdevice.h` | `7e7257bbf2cde670a74ba59b1de6dda418849030ba91d24c22b7c699140da25c` |
| `linuxkpi/include/linux/init.h` | `81231b9da9043438072ee42ac850ebca7a696e6cc694722760e2ca9d31f3db09` |
| `linuxkpi/include/linux/interrupt.h` | `02b9c197e60c2a3e85b93c4d2794233b0d655e861b5f1d484e0940e6a493168f` |
| `linuxkpi/include/linux/io.h` | `0451fa8534862e073e9820a84cd9bf3cfd9ac1585b738333170a44d99e13855e` |
| `linuxkpi/include/linux/iopoll.h` | `c299d32da29478f99210447da9f7a2d6a0284e7706a6d1ceae8a90ff643df949` |
| `linuxkpi/include/linux/ipv6.h` | `05c1961769e297fa0bd1e85208f232ced1a202d0d143f8217b01892e5af5eebf` |
| `linuxkpi/include/linux/jiffies.h` | `25ad4da4e81388819faf512e06d486bbae0c11aa7c087983a77337ccc4ec60e9` |
| `linuxkpi/include/linux/kern_levels.h` | `968d135e74aa5e2f9f5c6a6a785071d4d710bea5eb83343818b927a452c079ee` |
| `linuxkpi/include/linux/kernel.h` | `36063431b254c0dd3bbff65b06d01fd0b0d619a6026366d7a4b131f917bf5712` |
| `linuxkpi/include/linux/kobject.h` | `7267dc4fed26546941a77da2db78ff58260587509d5b570817df1ee981afc1c0` |
| `linuxkpi/include/linux/kref.h` | `984fb763e5413b241070e3a2acd11425cc3558cbd6d7afab6dd282dd60073b05` |
| `linuxkpi/include/linux/kthread.h` | `7d62e002ae021f82e4569c895ce11a4668641eb37fa4089ee43f838ca92a19d7` |
| `linuxkpi/include/linux/ktime.h` | `d0177d78aaea6f5856bbd7cc8deee8e85befc03bd7c7cd2aca99096d824b1c45` |
| `linuxkpi/include/linux/led-class-multicolor.h` | `e49e81f4c594ae3baef01779d8c3ded47d54b7e3a94390140db30a6429a30f05` |
| `linuxkpi/include/linux/leds.h` | `445e2f237adf4b2a8455750781bc52f9a892e31340d995d87e9d2ef7b90a5a4e` |
| `linuxkpi/include/linux/linkage.h` | `c4ce19a165d93b11e7d82bbea569316885b628a91f4839a9590f9748da0198d2` |
| `linuxkpi/include/linux/list.h` | `caf8ef6ca272f7ef4eb4a52c3512d5af6d6fb0b8a2b07c15e5082ed3fee725b6` |
| `linuxkpi/include/linux/lockdep.h` | `daaea9c063e4e24a610e29a495aebffb911cc6fe3cd763eea79b02b876d84a16` |
| `linuxkpi/include/linux/math64.h` | `44aaed2b93441c1e586c671766b168cee8b4476b286f45a8d3befbdc60cc67f1` |
| `linuxkpi/include/linux/mm.h` | `297ac6f8071fea2e1d55b5d57992b082808ba672b4cd5164e961be31f1a61b2e` |
| `linuxkpi/include/linux/mod_devicetable.h` | `87f7ab9105d3572120a0cabb4b0431e820ee7b2498d98b8ab9b02efe637de567` |
| `linuxkpi/include/linux/module.h` | `5820f61c52c764488a6d03a33ecc546239fc5c5a278393e36dcb7d1a1c208daa` |
| `linuxkpi/include/linux/mutex.h` | `03ea5f0e05a7dfdda2f7a13d513049f5504ccaecb711394cfcc9b839f0483eb4` |
| `linuxkpi/include/linux/namei.h` | `00d881bfc20570cbf93b38013954acea4c12f68034895ee604d7d6c0ff0d1b5c` |
| `linuxkpi/include/linux/netdevice.h` | `5478d5e28574df4f80e7daf8d1a14b54eb9c16d9f40d02bc1809b0ff68cc686d` |
| `linuxkpi/include/linux/notifier.h` | `3b5535615fb6f522bb1de612ff676b739894a6a99cb3b48b87a355d76ac725e1` |
| `linuxkpi/include/linux/overflow.h` | `648db9da579a602fbb6f831e864df42ba0d92812a4ddbd4a1f060506343c6fee` |
| `linuxkpi/include/linux/pci.h` | `9dff23360eb2f5cfea4b045023e70a7dba4d2064a37f610ecc858a498366b25f` |
| `linuxkpi/include/linux/percpu.h` | `169ad3ccd1581e70fdb20d4eee2208740b2a8a9e5c76be3324f08306cc74cfa8` |
| `linuxkpi/include/linux/pid.h` | `b122cbff8482f29d6302b4ffa463a225c2c942870dd98487b3b5c03ae50629c0` |
| `linuxkpi/include/linux/pm.h` | `05734a8d228d1137013605007c54b42776e226bad508e8b739d4740ab47884c0` |
| `linuxkpi/include/linux/printk.h` | `151acf35534355fc76a4d221fd9eec96ea422e0a53c7e7f74bcf1234c87bd621` |
| `linuxkpi/include/linux/proc_fs.h` | `6714c880f188d74c482d2ad91ca5fad6f8d00d74a3703ff09d10fdca30e4c885` |
| `linuxkpi/include/linux/ptp_clock_kernel.h` | `d1197271f4a60745f07a3874608733f28bf5bee26e6cd5a3a8e3431d69ab37e3` |
| `linuxkpi/include/linux/random.h` | `39acacebfb79e9d441957a985820a81c7ffcda85dc21fc354f13c78ce53f308e` |
| `linuxkpi/include/linux/rcupdate.h` | `d1636d39ddf48c4211b145478e5f1c52be10fe297c1e34ee7e198bbdc4a6b814` |
| `linuxkpi/include/linux/rfkill.h` | `9864e69e8b34b7041fbe8094f540c393ef03333ba1e9376eee8150429453c3df` |
| `linuxkpi/include/linux/rtnetlink.h` | `0d4527f8114f04237de2adcdf7941958731b977c42adbd4956db82afc4422156` |
| `linuxkpi/include/linux/scatterlist.h` | `51656bee334d9c5f53dfb7c8c35f4a69d831b2fc34f22b69446d25136cd159b7` |
| `linuxkpi/include/linux/sched.h` | `7605abfd310bec3bc2a1c3279e09b95bb4566811a71b09468893d729d45353a7` |
| `linuxkpi/include/linux/sem.h` | `b5b8c961d2b5ca5cb203f80a6b0f8194cf80663fe0f112d36bc6ec8a14158c90` |
| `linuxkpi/include/linux/semaphore.h` | `a4ee40d07c3f1215252cb87f7727ca508029d3f7ef8b470e80ae805ba7e55931` |
| `linuxkpi/include/linux/seq_file.h` | `413b257eba415853c1a8a36425ef5ad51947b4e3737c6bed58d4fb593e6bbf77` |
| `linuxkpi/include/linux/signal.h` | `bdfa47cee27e4027b219cab3974075c5042617ca65707d575486eb5af86c48fe` |
| `linuxkpi/include/linux/sizes.h` | `d78c8b5fac079cd53cee9c778eed309c61d2eea94c7a514b8294c7d9c3ec5d49` |
| `linuxkpi/include/linux/skbuff.h` | `4c2a6b0e1b1d7200ff88ac923e7c3e11ac696721c625d7158f5829a5e66318dc` |
| `linuxkpi/include/linux/slab.h` | `da227164354ae83b8f02e72477c74aea1f8daab3b6518e4580912b0c26f89d03` |
| `linuxkpi/include/linux/socket.h` | `42d3330e36216e66259b8a575a4dbaa4affb252a19dc88dbf33e9e277658b317` |
| `linuxkpi/include/linux/sort.h` | `54d46cc18da5d19568c910e3ea62da63ecb69c0d0a485074e387324bdfd8fc98` |
| `linuxkpi/include/linux/spinlock.h` | `dbac87ae966f50e637a627f9e02a7e8443f62891d26cf418cd26447b1cd659e6` |
| `linuxkpi/include/linux/sprintf.h` | `31d47ed787383abd548947687b454f4456a9d0e6b041d609ef49b98ae179c1ad` |
| `linuxkpi/include/linux/string.h` | `e15c8f66429fd22f45217dd4ff6807a2d4e0a224b707b04228c8378b4277119e` |
| `linuxkpi/include/linux/stringify.h` | `0a8003cb49f8077195dcd523f2ca81364b303b048b4d59b25edc0cdc8b746c6f` |
| `linuxkpi/include/linux/sysfs.h` | `163d067c4b9c345711123e0735ce14f0dfc306a9f36b400cfe7ebf33f421c921` |
| `linuxkpi/include/linux/tcp.h` | `1c64c58e1f9fe456474c91c46ea0677755111bcd874b1161c54a26732b415a08` |
| `linuxkpi/include/linux/time.h` | `f08308b54529a691ec31dbb9cc303bd2a30233d1eaae05fdeae974b15e298af1` |
| `linuxkpi/include/linux/timekeeping.h` | `45957814b92866b7bc6b6fedad8ceac59a52e8ee99e5ef216e1698c22742a74d` |
| `linuxkpi/include/linux/timer.h` | `b9dc54a5a464eb04df3ea7b814dbef08722ee43b15f270fcd90814f6c182a63b` |
| `linuxkpi/include/linux/tracepoint.h` | `7a3d8abc840baa4304bdac34b2fad7e5acf1bdc3ca93b3a72d5e590acb4b480e` |
| `linuxkpi/include/linux/types.h` | `ba4dd24e096f9cac1a36b4e5a5c41ba5dc73f4aae71f4d89b1aac6597a130aaf` |
| `linuxkpi/include/linux/udp.h` | `c678b5252e85d5f11e7bc9d336522ff5d220180613f6516673bfc665b84e5a0f` |
| `linuxkpi/include/linux/unaligned.h` | `e0ba76ac87d44e1e15f7ec90da458590965871d032a3175acbc562e3408ab8f9` |
| `linuxkpi/include/linux/usb.h` | `d6455cce3c745a5ddbeff595028dc85473ff50e5ec5a3ce0b45a166f9499351a` |
| `linuxkpi/include/linux/utsname.h` | `33498610a23f2350e197d660cc4bbabcf764b0fcba8bfc3e28ed06c96f8c417f` |
| `linuxkpi/include/linux/uuid.h` | `a837bbaab4faecccd2f5ef3025c2f0f29d58b8af0e3930edd9e9705f4de48b02` |
| `linuxkpi/include/linux/version.h` | `7c72b0f077c6b49674fe91deee847ebf89d8e7862dbdad7fd0553dcf74c5bc9d` |
| `linuxkpi/include/linux/vmalloc.h` | `093ca612ed70689ae4ec18af1e0b7e80a521e9b6237add208e6dbec23aac4b54` |
| `linuxkpi/include/linux/wait.h` | `e4902686a1f914b0de9774982a7c1ba8fb77d8304a22bc6f8b7de3f8ada855c8` |
| `linuxkpi/include/linux/wireless.h` | `33c1630a888daac3cec0c651ce7e320df8329c72642b5226477969d810e2d815` |
| `linuxkpi/include/linux/workqueue.h` | `87b7afc734222c82ef8f5b6db1187c8de4b4873d9e753575cdde9169460e75ac` |
| `linuxkpi/include/linux/device/driver.h` | `ff58c61b4c82a34a0196e6b51954abc1c88afe9e023ed01ec6eaa8a2e6fcc7f8` |
| `linuxkpi/include/linux/device-id/pci.h` | `d3a2275033a05a72d5f7cf2f68285c09e3852ba9805add11331bf4a4b8e8941f` |
| `linuxkpi/include/linux/device-id/sdio.h` | `883bf4ccaf75dcc27dd4862f8800f1b05bf811f8136926516caeed11b9242436` |
| `linuxkpi/include/linux/mmc/card.h` | `124abb324c9eb14d9bf8f201cd2ee3827545eca767c52601a537bc5495472750` |
| `linuxkpi/include/linux/mmc/host.h` | `85f19f3a35bfb07b39caf0673b3fd151dd1defcb919af50d6de112191604b12f` |
| `linuxkpi/include/linux/mmc/pm.h` | `50d681ba38d8dabba6768892e969d63240226f414f6e81c386ab735434e7db85` |
| `linuxkpi/include/linux/mmc/sdio.h` | `5bf920761961f8619e3172b34455184c13e0115b1f4cf98ad2bc7fa1dc215a47` |
| `linuxkpi/include/linux/mmc/sdio_func.h` | `ef3bcf2946c0e0f2ec70aee538e929f89de89d7bd888b5704902a15141578d18` |
| `linuxkpi/include/linux/mmc/sdio_ids.h` | `fe1130150760485f40d6483c0ee6b135f0f7152278c2ecdf8424637144dea8db` |
| `linuxkpi/include/linux/sched/signal.h` | `077ad2baf41cdec575cf3f2f8f7b774474f42ce0a841a0f89bb0bec9b2ed3a8a` |
| `linuxkpi/include/linux/sched/types.h` | `7b77d88b87357748c7335e7238074d03a72fc803e81db6f2ce8c9ba050a56ecf` |
| `linuxkpi/include/linux/usb/ch9.h` | `d420412d8f249560c2e52e638986c4bdddb19e91b574d2cdd5353d3e033becb3` |
| `linuxkpi/include/net/addrconf.h` | `4256277080825cb5752df49b700d5d34fd8a361c54ef396622bd3dc2b66a1e42` |
| `linuxkpi/include/net/checksum.h` | `f5784a709eda3208f7765bca42be0f72f733dc47af4927a7224d81e9d8cd8d61` |
| `linuxkpi/include/net/gso.h` | `3494bd04bef69be576433f6472e46579268d7bf8035834fadd33fccf80c630b2` |
| `linuxkpi/include/net/ieee80211_radiotap.h` | `1977f29b1e27656abe66463ba031bbd3f802dcf0e3a9d5b1be0440bad399699e` |
| `linuxkpi/include/net/ip.h` | `c86333c86b46cc9942aba1af280c8516583852c4aa148fc7c5a904cc6f9c7fa7` |
| `linuxkpi/include/net/ip6_checksum.h` | `9ef602fbfa7277980af160cce3f041b94e82b361e794786a492691911fb98ca1` |
| `linuxkpi/include/net/ipv6.h` | `a679bf6326a988172333c23e68a738bc53e534bc5ffc766dedb83ff47d7b65d2` |
| `linuxkpi/include/net/iw_handler.h` | `d179fd56f4cec9a9b9a50ce78b40a9e5c42d3c5824375e2f1fd69157b2e5f15f` |
| `linuxkpi/include/net/ndisc.h` | `099ed23da66eed0fa5b966de24f478ff3195144006670ef66571f2e8fb8a2d11` |
| `linuxkpi/include/net/net_namespace.h` | `55882951baabf72506dd8c446b7b28b768935c49fb156c8b50a8d94e816f11d0` |
| `linuxkpi/include/net/netlink.h` | `311d16d53c5c9060c8af0b71b9c3182211b3cd11693cab879db9c838f8e944a1` |
| `linuxkpi/include/net/rtnetlink.h` | `4dba5dcc2f284c8de66e5200c1da2c2c12f7f87a70a39fc4e2f83c47515ade82` |
| `linuxkpi/include/net/tcp.h` | `4fea9dbbee6b91c91cb1455c676303fd6c64d25b0ab1af6efe19c6b174ffbc25` |
| `linuxkpi/include/net/tso.h` | `4bf9eea0553b26cd3a7f482f87259194d8f47d7cdfb61559f8f3fca017c0515b` |
| `linuxkpi/include/trace/define_trace.h` | `cd6904588b4fa9c84e3d3751a87754e187e7329104d7c37d4bbd1da6603d0641` |
| `linuxkpi/include/uapi/linux/limits.h` | `d17a634868484f850cd4921500fad55c59ba15078499d4972b3d0c5400733eb2` |
| `linuxkpi/skbuff/DIVERGENCES.md` | `e74228d0cf8e0ad950932ebf76790cd64e60b1098ceaf50c46ad291170d7eb74` |
| `linuxkpi/skbuff/PROVENANCE.md` | `0c02d6703db8da605709415760a269fb282452d33e424fe4599969cc1f271822` |
| `linuxkpi/skbuff/skbuff_pool.c` | `a843e3f61aeea203549bfffe641336ace6eba49c54f282fb88e85f9c75f29380` |
| `linuxkpi/skbuff/skbuff_pool.h` | `cd3ce0fc442b9f3af64cc74176d56840ef1771da3a58c3a51700814c3d69701d` |
| `linuxkpi/usb/linuxkpi_usb.c` | `00238a28975cebfb6dcd381f731e60b1e1c8bd94dac9dcdc3e58092e6f33a1e9` |
| `linuxkpi/usb/linuxkpi_usb.h` | `279e666e9b4ef7a9421530346fab348fd6abdc2befc737131fb57a21daacafc3` |
| `linuxkpi/usb/lkpi_usb_backend.h` | `4e81d21e3ab76be6e961a104f80f7fa0b6007cc945e1031cd066a4764ea64141` |

## Re-deriving

```sh
tools/import-linuxkpi.sh --from ../project_rea_wcam/freewificam
tools/import-linuxkpi.sh --check
```
