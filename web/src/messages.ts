// plain messages for the engine's status codes, the same codes the cli
// exits with, worded for what the person was trying to do

import { Status } from "./engine";

export type Action = "carrier" | "encode" | "decode" | "detect";

export function explain(action: Action, status: number): string {
    switch (status) {
        case Status.format:
            if (action === "decode") {
                return "Nothing hidden by this tool was found. Either the image holds no data, it is not a "
                    + "BMP or PNG, or it was encrypted with a password, which only the command line tool can open.";
            }
            return "This file can't be used. It has to be a 24 bit uncompressed BMP or an 8 bit PNG. "
                + "16 bit PNGs, JPEGs and other formats need converting first.";
        case Status.capacity:
            return "That doesn't fit in this image. Hide something shorter or use a bigger picture.";
        case Status.corrupt:
            return "Something was hidden here, but it is damaged: its checksum does not match. "
                + "The image was probably edited or recompressed after encoding.";
        case Status.crypto:
            return "This needs encryption, which the browser version doesn't include. Use the command line tool.";
        case Status.memory:
            return "The browser ran out of memory. Try a smaller image.";
        default:
            return "Something went wrong (engine status " + status + ").";
    }
}
