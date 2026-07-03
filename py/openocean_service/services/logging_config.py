from __future__ import annotations

import logging
from logging.handlers import RotatingFileHandler

from openocean_service.config import ServiceConfig


def configure_service_logging(config: ServiceConfig) -> logging.Logger:
    config.logs_root.mkdir(parents=True, exist_ok=True)
    logger = logging.getLogger("openocean_service")
    logger.setLevel(logging.INFO)
    logger.propagate = False
    expected_path = str(config.service_log_path)
    for handler in logger.handlers:
        if isinstance(handler, RotatingFileHandler) and handler.baseFilename == expected_path:
            return logger
    for handler in list(logger.handlers):
        if isinstance(handler, RotatingFileHandler):
            logger.removeHandler(handler)
            handler.close()
    handler = RotatingFileHandler(
        config.service_log_path,
        maxBytes=config.log_max_bytes,
        backupCount=config.log_backup_count,
        encoding="utf-8",
    )
    handler.setFormatter(
        logging.Formatter("%(asctime)s %(levelname)s %(name)s %(message)s")
    )
    logger.addHandler(handler)
    return logger
