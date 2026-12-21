Experimental NVX NT 3.1 miniport using the WINVBE NT3X display DDI.
Offers VBE 8/15/16/24/32-bpp modes; 8-bpp palettes use VBE 4F09. Scans NVIDIA display functions and matches the VBE linear framebuffer to the active NVIDIA BAR1. NVIDIA PCI BARs are not resized or rewritten. No OpenRM startup or acceleration is enabled.
NT 3.1 imports were audited; PE is about 10 MiB. Runtime boot is not yet verified.
Install this folder using NT Setup Display > Other to try the NVX shim miniport.
